#include "native_authoring_shared.hpp"
#include <noveltea/core/json_access.hpp>
#include <jsoncons_ext/jsonpointer/jsonpointer.hpp>
#include <noveltea/core/model_playback.hpp>
#include <noveltea/core/model_playback_catalog.hpp>
#include <noveltea/core/prepared_model_codec.hpp>
#include <noveltea/core/stage_node_attachment_registry.generated.hpp>
#if NOVELTEA_ENABLE_OZZ_ANIMATION
#include "model_ozz_conversion.hpp"
#endif
#include "color_matrix.hpp"
#include "contracts.hpp"
#include "native_authoring_messages.hpp"
#include "native_authoring_resources.hpp"
#include "native_compiled_project.hpp"
#include "model_preparation.hpp"
#include "source_authority.hpp"
#include "embedded_material_registry.hpp"
#include <noveltea/core/player_bootstrap.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = core::json_access;

const Json& object(const Json& value, std::string_view key)
{
    static const Json empty = Json::object();
    const auto* it = json_access::member(value, key);
    return it && it->is_object() ? *it : empty;
}

const Json& array(const Json& value, std::string_view key)
{
    static const Json empty = Json::array();
    const auto* it = json_access::member(value, key);
    return it && it->is_array() ? *it : empty;
}

Json optional(const Json& value, std::string_view key)
{
    return value.is_object() && value.contains(std::string(key)) ? value.at(std::string(key))
                                                                 : Json(nullptr);
}

std::string string(const Json& value, std::string_view key)
{
    const auto item = optional(value, key);
    return item.is_string() ? item.as<std::string>() : std::string{};
}

std::string escape(std::string_view text)
{
    std::string result;
    for (char ch : text) {
        if (ch == '~')
            result += "~0";
        else if (ch == '/')
            result += "~1";
        else
            result += ch;
    }
    return result;
}

Json reference(const Json& ref, std::string_view kind)
{
    if (ref.is_null())
        return nullptr;
    if (!ref.is_object() || !object(ref, "$ref").contains("id"))
        throw std::runtime_error("Expected a normalized " + std::string(kind) + " reference.");
    return Json::object({{"kind", kind}, {"id", object(ref, "$ref").at("id")}});
}

Json with_ref(const Json& original, std::string_view field, std::string_view kind)
{
    Json result = original;
    result[std::string(field)] = reference(original.at(std::string(field)), kind);
    return result;
}

Json map_array(const Json& source, const std::function<Json(const Json&)>& transform)
{
    Json result = Json::array();
    for (const auto& element : source.array_range())
        result.push_back(transform(element));
    return result;
}

Json sorted_strings(const Json& values)
{
    Json output = values;
    std::sort(output.array_range().begin(), output.array_range().end());
    return output;
}

struct AuthoredMaterialPipeline {
    bool engine_3d = false;
    std::optional<std::string> alpha_mode;
    // An authored vertex or varying stage replaces the engine's.
    bool custom_geometry = false;
    // The program no longer ends in the engine's own fragment stage.
    bool custom_output = false;
};

// The nearest authored alpha mode wins; none means the preset default, which is opaque.
AuthoredMaterialPipeline authored_material_pipeline(const Json& project, std::string id)
{
    AuthoredMaterialPipeline result;
    std::optional<std::string> fragment;
    bool custom_geometry = false;
    const auto& materials = object(project, "materials");
    for (std::size_t depth = 0; depth < materials.size() && materials.contains(id); ++depth) {
        const auto& data = materials.at(id).at("data");
        if (!result.alpha_mode && data.contains("alphaMode"))
            result.alpha_mode = data.at("alphaMode").as<std::string>();
        const auto shader = object(data, "shader");
        custom_geometry |= shader.contains("vertex") || shader.contains("varying");
        if (!fragment && shader.contains("fragment"))
            fragment = shader.at("fragment").at("path").as<std::string>();
        const auto& base = data.at("base");
        if (base.at("kind") != "material") {
            const auto preset = base.at("preset").as<std::string>();
            result.engine_3d = preset.starts_with("engine-3d");
            // Canvas grading swaps in a variant of the whole system quad program, so there a
            // custom vertex stage also counts.
            const bool engine_fragment =
                !fragment || (result.engine_3d ? fragment->starts_with("engine:/world/")
                                               : *fragment == "engine:/fs_quad.sc");
            result.custom_geometry = custom_geometry;
            result.custom_output = !engine_fragment || (!result.engine_3d && custom_geometry);
            break;
        }
        id = base.at("material").at("$ref").at("id").as<std::string>();
    }
    return result;
}

Json text(const Json& project, const NativeMessageProjection& messages, const Json& value,
          const std::string& path)
{
    return lower_authoring_text(project, messages, value, path);
}

Json label_text(const Json& project, const NativeMessageProjection& messages, const Json& label,
                const std::string& path)
{
    return text(project, messages,
                Json::object({{"markup", "plain"},
                              {"source", Json::object({{"kind", "inline"}, {"text", label}})}}),
                path);
}

Json property_value(const Json& project, const NativeMessageProjection& messages, const Json& value)
{
    return lower_authoring_message_value(project, messages, value);
}

Json material_overrides(const Json& app)
{
    Json result = Json::object();
    Json parameters = Json::array();
    for (const auto& [name, override] : object(app, "parameters").object_range()) {
        Json source = override.at("source");
        if (source.at("kind") == "literal") {
            if (source.at("value").is_null())
                throw std::runtime_error("Validated Material literal cannot lower a null value.");
            Json value = source.at("value");
            if (override.at("type") == "color" && value.is_array() && value.size() == 4)
                value = Json::object({{"r", value.at(0)},
                                      {"g", value.at(1)},
                                      {"b", value.at(2)},
                                      {"a", value.at(3)}});
            source["value"] = Json::object({{"type", override.at("type")}, {"value", value}});
        }
        parameters.push_back(
            Json::object({{"name", name}, {"type", override.at("type")}, {"source", source}}));
    }
    if (!parameters.empty())
        result["materialParameters"] = std::move(parameters);
    Json textures = Json::array();
    for (const auto& [name, override] : object(app, "textures").object_range()) {
        Json texture = override;
        texture["name"] = name;
        if (override.contains("source"))
            texture["source"] = reference(override.at("source"), "asset");
        textures.push_back(std::move(texture));
    }
    if (!textures.empty())
        result["materialTextures"] = std::move(textures);
    return result;
}

Json material_application(const Json& app)
{
    Json result = material_overrides(app);
    result["material"] =
        app.is_null() ? Json(nullptr) : reference(optional(app, "material"), "material");
    return result;
}

Json visual(const Json& source)
{
    if (source.is_null())
        return nullptr;
    if (string(source, "kind") == "image")
        return Json::object({{"kind", "image"}, {"image", reference(source.at("image"), "asset")}});
    if (string(source, "kind") == "video") {
        auto result = source;
        result["video"] = reference(source.at("video"), "asset");
        if (result.contains("transparency") && result.at("transparency").is_object()) {
            auto& transparency = result.at("transparency");
            if (string(transparency, "mode") == "external-mask" && transparency.contains("mask"))
                transparency["mask"] = reference(transparency.at("mask"), "asset");
        }
        return result;
    }
    if (string(source, "kind") == "animation")
        return Json::object({{"kind", "animation"},
                             {"animation", reference(source.at("animation"), "animation")},
                             {"motionId", optional(source, "motionId")},
                             {"playback", optional(source, "playback")}});
    throw std::runtime_error("Invalid normalized visual kind.");
}

Json condition(const Json& source);

Json operand(const Json& source)
{
    if (source.is_null() || !source.is_object())
        return source;
    Json result = source;
    for (const auto& [field, kind] : {std::pair{"room", "room"},
                                      {"character", "character"},
                                      {"interactable", "interactable"},
                                      {"trait", "trait"},
                                      {"variable", "property"}})
        if (result.contains(field) && result.at(field).is_object() &&
            result.at(field).contains("$ref"))
            result[field] = reference(result.at(field), kind);
    for (auto& entry : result.object_range()) {
        auto& value = entry.value();
        if (entry.key() != "kind" && value.is_object() && !value.contains("$ref"))
            value = operand(value);
    }
    return result;
}

Json condition(const Json& source)
{
    const auto kind = string(source, "kind");
    if (kind == "always")
        return source;
    if (kind == "profile-unlocked" || kind == "profile-property")
        return source;
    if (kind == "lua-predicate")
        return Json::object({{"kind", "lua-predicate"}, {"source", source.at("source")}});
    if (kind == "not")
        return Json::object({{"kind", "not"}, {"condition", condition(source.at("condition"))}});
    if (kind == "all" || kind == "any") {
        return Json::object(
            {{"kind", kind}, {"conditions", map_array(array(source, "conditions"), condition)}});
    }
    if (kind == "variable-comparison") {
        Json result = Json::object({{"kind", "global-property-comparison"},
                                    {"property", reference(source.at("variable"), "property")},
                                    {"operator", source.at("operator")}});
        if (source.contains("value"))
            result["value"] = source.at("value");
        return result;
    }
    if (kind == "property-comparison" || kind == "trait-presence" ||
        kind == "location-comparison" || kind == "inventory-quantity-comparison") {
        Json result = operand(source);
        if (kind == "inventory-quantity-comparison") {
            auto& matcher = result["matcher"];
            if (matcher.contains("definition") && !matcher["definition"].is_null())
                matcher["definition"] =
                    reference(source.at("matcher").at("definition"), "interactable-definition");
            matcher["traits"] =
                map_array(array(source.at("matcher"), "traits"),
                          [](const Json& item) { return reference(item, "trait"); });
        }
        return result;
    }
    throw std::runtime_error("Invalid normalized Condition kind '" + kind + "'.");
}

Json selector(const Json& original)
{
    const auto kind = string(original, "kind");
    if (kind == "trait")
        return with_ref(original, "trait", "trait");
    if (kind == "interactable-definition" || kind == "interactable-feature")
        return with_ref(original, "interactableDefinition", "interactable-definition");
    if (kind == "exact") {
        Json result = original;
        result["subject"] = operand(original.at("subject"));
        return result;
    }
    return original;
}

Json owner_contract(const Json& project, const NativeMessageProjection& messages, const Json& prop,
                    bool include_default)
{
    Json result =
        Json::object({{"id", prop.at("id")},
                      {"label", json_access::value_or(prop, "label", string(prop, "id"))},
                      {"description", json_access::value_or(prop, "description", std::string(""))},
                      {"type", prop.at("type")},
                      {"nullable", prop.at("nullable")},
                      {"enumValues", array(prop, "enumValues")}});
    if (include_default && prop.contains("defaultValue"))
        result["defaultValue"] = property_value(project, messages, prop.at("defaultValue"));
    return result;
}

Json property_base(const Json& project, const NativeMessageProjection& messages,
                   const std::string& id, const Json& record)
{
    Json assignments = Json::array();
    for (const auto& p : array(record, "localProperties").array_range())
        assignments.push_back(
            Json::object({{"propertyId", p.at("id")},
                          {"value", property_value(project, messages, p.at("value"))}}));
    return Json::object({{"id", id},
                         {"traits", sorted_strings(array(record, "traits"))},
                         {"propertyAssignments", assignments}});
}

Json inventory(const Json& value)
{
    auto owner = operand(value.at("owner"));
    return Json::object(
        {{"owner", owner},
         {"inventoryId",
          string(owner, "kind") == "project" ? Json("player") : value.at("inventoryId")}});
}

Json location(const Json& value)
{
    const auto kind = string(value, "kind");
    if (kind == "unplaced")
        return Json::object({{"kind", kind}});
    if (kind == "room")
        return Json::object({{"kind", kind}, {"room", reference(value.at("room"), "room")}});
    if (kind == "inventory")
        return Json::object({{"kind", kind}, {"inventory", inventory(value.at("inventory"))}});
    throw std::runtime_error("Invalid normalized location.");
}

Json highlight(const Json& source)
{
    if (string(source, "kind") != "material")
        return source;
    Json result = material_application(source.at("materialApplication"));
    result["kind"] = "material";
    return result;
}

Json hotspot_target(const Json& source)
{
    if (string(source, "kind") != "subject")
        return source;
    Json result = source;
    result["subject"] = operand(source.at("subject"));
    return result;
}

Json hotspot(const Json& source, bool room)
{
    Json result = source;
    result["condition"] = condition(source.at("condition"));
    result["highlight"] = highlight(source.at("highlight"));
    result["target"] = hotspot_target(source.at("target"));
    if (room)
        result["shape"] =
            Json::object({{"kind", "rect"}, {"bounds", source.at("shape").at("bounds")}});
    else if (result.contains("shape") && string(result.at("shape"), "kind") == "rect")
        result["shape"]["motionTracks"] = array(source.at("shape"), "motionTracks");
    if (!result.contains("cursor"))
        result["cursor"] = nullptr;
    return result;
}

Json feature(const Json& project, const NativeMessageProjection& messages, const Json& source,
             bool defaults)
{
    Json result = property_base(project, messages, string(source, "id"), source);
    result["properties"] = map_array(
        array(source, defaults ? "defaultProperties" : "localProperties"),
        [&](const Json& prop) { return owner_contract(project, messages, prop, defaults); });
    result["label"] = source.at("label");
    result["inventories"] = array(source, "inventories");
    return result;
}

Json navigation_transition(const Json& value)
{
    Json result = value;
    result["durationMs"] = string(value, "kind") == "cut" ? Json(0) : value.at("durationMs");
    result["color"] = string(value, "kind") == "fade" ? value.at("color") : Json(nullptr);
    if (value.contains("material") && !value.at("material").is_null())
        result["material"] = reference(value.at("material"), "material");
    if (value.contains("stage") && !value.at("stage").is_null())
        result["stage"] = reference(value.at("stage"), "stage");
    if (value.contains("track") && !value.at("track").is_null())
        result["track"] = reference(value.at("track"), "motion-track");
    return result;
}

Json layout_source(const Json& source)
{
    if (string(source, "sourceMode") == "asset" && !optional(source, "sourceAsset").is_null())
        return Json::object(
            {{"kind", "asset"}, {"asset", reference(source.at("sourceAsset"), "asset")}});
    return Json::object({{"kind", "inline"}, {"text", source.at("sourceText")}});
}

Json state_shape(const Json& source)
{
    Json result = Json::object({{"type", source.at("type")},
                                {"nullable", source.at("nullable")},
                                {"hasDefault", source.contains("defaultValue")},
                                {"defaultValue", optional(source, "defaultValue")}});
    if (string(source, "type") == "array")
        result["items"] = state_shape(source.at("items"));
    else if (string(source, "type") == "object") {
        Json fields = Json::array();
        for (const auto& [id, field] : object(source, "fields").object_range())
            fields.push_back(Json::object({{"id", id},
                                           {"required", field.at("required")},
                                           {"shape", state_shape(field.at("shape"))}}));
        result["fields"] = std::move(fields);
    }
    return result;
}

Json layout_contract(const Json& source)
{
    Json inputs = Json::array(), signals = Json::array();
    for (const auto& [id, input] : object(source, "inputs").object_range())
        inputs.push_back(Json::object({{"id", id},
                                       {"type", input.at("type")},
                                       {"nullable", input.at("nullable")},
                                       {"hasDefault", input.contains("defaultValue")},
                                       {"defaultValue", optional(input, "defaultValue")}}));
    for (const auto& [id, signal] : object(source, "signals").object_range()) {
        Json fields = Json::array();
        for (const auto& [field_id, field] : object(signal, "fields").object_range())
            fields.push_back(Json::object({{"id", field_id},
                                           {"type", field.at("type")},
                                           {"nullable", field.at("nullable")},
                                           {"required", field.at("required")}}));
        signals.push_back(Json::object({{"id", id}, {"fields", fields}}));
    }
    Json hud = nullptr;
    if (const auto raw_hud = optional(source, "hud"); !raw_hud.is_null() && raw_hud.is_object()) {
        Json fields = Json::array(), events = Json::array();
        for (const auto& [id, shape] : object(raw_hud, "fields").object_range())
            fields.push_back(Json::object({{"id", id}, {"shape", state_shape(shape)}}));
        for (const auto& [id, event] : object(raw_hud, "events").object_range()) {
            Json event_fields = Json::array();
            for (const auto& [field_id, field] : object(event, "fields").object_range())
                event_fields.push_back(Json::object({{"id", field_id},
                                                     {"required", field.at("required")},
                                                     {"shape", state_shape(field.at("shape"))}}));
            events.push_back(Json::object({{"id", id}, {"fields", std::move(event_fields)}}));
        }
        hud = Json::object({{"fields", std::move(fields)}, {"events", std::move(events)}});
    }
    Json feeds = Json::array();
    if (const auto raw_feeds = optional(source, "feeds");
        !raw_feeds.is_null() && raw_feeds.is_object()) {
        for (const auto& [id, port] : raw_feeds.object_range())
            feeds.push_back(Json::object(
                {{"id", id},
                 {"forwardInput", core::json_access::value_or(port, "forwardInput", false)}}));
    }
    return Json::object(
        {{"inputs", inputs},
         {"signals", signals},
         {"state",
          optional(source, "state").is_null() ? Json(nullptr) : state_shape(source.at("state"))},
         {"hud", std::move(hud)},
         {"feeds", std::move(feeds)}});
}

Json layouts(const Json& project, const NativeMessageProjection& messages)
{
    Json result = Json::array();
    for (const auto& [id, record] : object(project, "layouts").object_range()) {
        const auto& data = record.at("data");
        const auto contract = layout_contract(object(data, "contract"));
        Json entry = Json::object(
            {{"id", id},
             {"kind", data.at("layoutKind")},
             {"target", data.at("target")},
             {"scalePolicy",
              optional(data, "scalePolicy").is_null()
                  ? Json::object({{"ui", (string(data, "target") == "scene-overlay" ||
                                          string(data, "target") == "room-overlay" ||
                                          string(data, "target") == "custom-overlay")
                                             ? "ignore"
                                             : "inherit"},
                                  {"text", "inherit"}})
                  : data.at("scalePolicy")},
             {"rml", layout_source(data.at("rml"))},
             {"rcss", layout_source(data.at("rcss"))},
             {"lua", Json::object({{"kind", "inline"}, {"text", data.at("lua").at("sourceText")}})},
             {"script", Json::object({{"enabled", data.at("script").at("enabled")},
                                      {"namespace", optional(data.at("script"), "namespace")}})},
             {"mount", Json::object({{"defaultParent", optional(data.at("mount"), "defaultParent")},
                                     {"scopedStyles", data.at("mount").at("scopedStyles")}})}});
        if (!contract.at("inputs").empty() || !contract.at("signals").empty() ||
            !contract.at("state").is_null() || !contract.at("hud").is_null() ||
            !contract.at("feeds").empty())
            entry["contract"] = contract;
        const auto rml_path = "/layouts/" + escape(id) + "/data/rml/sourceText";
        if (entry["rml"].at("kind") == "inline" && messages.rewritten_rml.contains(rml_path))
            entry["rml"]["text"] = messages.rewritten_rml.at(rml_path);
        const auto lua_path = "/layouts/" + escape(id) + "/data/lua/sourceText";
        if (messages.rewritten_sources.contains(lua_path))
            entry["lua"]["text"] = messages.rewritten_sources.at(lua_path);
        Json dependencies = Json::object({{"scripts", Json::array()}});
        const auto& authored = object(data, "dependencies");
        for (const auto* name : {"images", "fonts", "stylesheets", "data"})
            dependencies[name] = map_array(array(authored, name),
                                           [](const Json& ref) { return reference(ref, "asset"); });
        dependencies["materials"] = map_array(array(authored, "materials"), [](const Json& app) {
            return material_application(app);
        });
        for (const auto& path : array(authored, "scripts").array_range())
            dependencies["scripts"].push_back("project:/" + path.as<std::string>());
        entry["dependencies"] = std::move(dependencies);
        result.push_back(std::move(entry));
    }
    return result;
}

Json settings(const Json& project, const NativeMessageProjection& messages)
{
    const auto& source = project.at("settings");
    Json result;
    if (source.contains("dialogueLineMetaShape"))
        result["dialogueLineMetaShape"] = state_shape(source.at("dialogueLineMetaShape"));
    if (source.contains("rollback"))
        result["rollback"] = source.at("rollback");
    for (const auto* key : {"display", "accessibility", "audio"})
        result[key] = source.at(key);
    result["cursors"] = source.at("cursors");
    for (auto& cursor : result["cursors"]["named"].array_range())
        cursor["image"] = reference(cursor.at("image"), "asset");
    const auto& inventory_settings = source.at("inventory");
    result["inventory"] = Json::object(
        {{"playerInventory", nullptr},
         {"defaultLayout", reference(optional(inventory_settings, "defaultLayout"), "layout")}});
    result["interaction"] = Json::object(
        {{"defaultVerbMenuLayout",
          reference(optional(source.at("interaction"), "defaultVerbMenuLayout"), "layout")}});
    const auto& title = source.at("titleScreen");
    result["titleScreen"] =
        Json::object({{"titleImage", reference(optional(title, "titleImage"), "asset")},
                      {"showProjectTitle", title.at("showProjectTitle")},
                      {"showAuthor", title.at("showAuthor")},
                      {"subtitle", label_text(project, messages, title.at("subtitle"),
                                              "/settings/titleScreen/subtitle")},
                      {"startLabel", label_text(project, messages, title.at("startLabel"),
                                                "/settings/titleScreen/startLabel")}});
    result["roomNavigationTransition"] =
        navigation_transition(source.at("presentation").at("roomNavigationTransition"));
    Json system = Json::array();
    const auto& system_layouts = object(source.at("ui"), "systemLayouts");
    for (const auto* role :
         {"title", "game-hud", "pause-menu", "save-menu", "load-menu", "settings-menu", "text-log",
          "modal", "debug-overlay", "command-builder", "scene-text", "scene-choice", "dialogue",
          "licenses"})
        system.push_back(Json::object(
            {{"role", role}, {"layout", reference(optional(system_layouts, role), "layout")}}));
    result["systemLayouts"] = std::move(system);
    return result;
}

Json traits(const Json& project, const NativeMessageProjection& messages)
{
    Json result = Json::array();
    for (const auto& [id, trait] : object(project, "traits").object_range())
        result.push_back(Json::object(
            {{"id", id},
             {"label", trait.at("label")},
             {"description", json_access::value_or(trait, "description", std::string(""))},
             {"ownerKinds", sorted_strings(array(trait, "ownerKinds"))},
             {"properties", map_array(array(trait, "properties"), [&](const Json& prop) {
                  return owner_contract(project, messages, prop, true);
              })}}));
    return result;
}

Json properties(const Json& project, const NativeMessageProjection& messages)
{
    Json result = Json::array();
    for (const auto& [family, kind] : {std::pair{"rooms", "room"}, {"characters", "character"}})
        for (const auto& [id, record] : object(project, family).object_range()) {
            std::set<std::string> seen;
            const auto add = [&](const Json& prop) {
                const auto property_id = prop.at("id").as<std::string>();
                if (!seen.insert(property_id).second)
                    return;
                Json owner = Json::object(
                    {{"kind", kind}, {kind, Json::object({{"kind", kind}, {"id", id}})}});
                Json item = owner_contract(project, messages, prop, false);
                item.erase("defaultValue");
                item["owner"] = std::move(owner);
                item["scope"] = "identity";
                result.push_back(std::move(item));
            };
            for (const auto& prop : array(record, "localProperties").array_range())
                add(prop);
            for (const auto& trait_id : array(record, "traits").array_range()) {
                const auto& trait = object(object(project, "traits"), trait_id.as<std::string>());
                const auto& allowed = array(trait, "ownerKinds");
                if (std::find(allowed.array_range().begin(), allowed.array_range().end(),
                              Json(kind)) == allowed.array_range().end())
                    continue;
                for (const auto& prop : array(trait, "properties").array_range())
                    add(prop);
            }
        }
    return result;
}

Json scene(const Json& project, const NativeMessageProjection& messages, const std::string& id,
           const Json& data)
{
    Json inputs = Json::array();
    for (const auto& input : array(data, "inputs").array_range()) {
        Json item = Json::object({{"id", input.at("id")},
                                  {"label", input.at("label")},
                                  {"type", input.at("type")},
                                  {"nullable", input.at("nullable")}});
        if (input.contains("defaultValue"))
            item["defaultValue"] = input.at("defaultValue");
        inputs.push_back(std::move(item));
    }
    const auto& stage = data.at("stage");
    Json lowered_stage;
    if (stage.at("kind") == "inherited")
        lowered_stage = Json::object({{"kind", "inherited"}});
    else if (stage.at("kind") == "staged-room")
        lowered_stage =
            Json::object({{"kind", "staged-room"}, {"room", reference(stage.at("room"), "room")}});
    else {
        const auto& background = stage.at("background");
        Json lowered_background = material_application(optional(background, "materialApplication"));
        lowered_background["asset"] = reference(optional(background, "asset"), "asset");
        lowered_background["color"] = background.at("color");
        lowered_background["fit"] = background.at("fit");
        lowered_stage = Json::object({{"kind", "blank"},
                                      {"background", lowered_background},
                                      {"layout", reference(optional(stage, "layout"), "layout")}});
    }
    return Json::object({{"id", id},
                         {"displayName", label_text(project, messages, data.at("displayName"),
                                                    "/scenes/" + escape(id) + "/data/displayName")},
                         {"inputs", inputs},
                         {"outcomes", array(data, "outcomes")},
                         {"stage", lowered_stage}});
}

Json dialogue(const Json& project, const NativeMessageProjection& messages, const std::string& id,
              const Json& data)
{
    return Json::object(
        {{"id", id},
         {"displayName", label_text(project, messages, data.at("displayName"),
                                    "/dialogues/" + escape(id) + "/data/displayName")},
         {"defaultSpeaker", reference(optional(data, "defaultSpeaker"), "character")},
         {"stageSlots", Json::array()},
         {"mediaSlots", Json::array()},
         {"settings", data.at("settings")}});
}

Json verb(const Json& project, const NativeMessageProjection& messages, const std::string& id,
          const Json& data)
{
    Json slots = Json::array(), offers = Json::array();
    const auto root = "/verbs/" + escape(id) + "/data/";
    for (const auto& slot : array(data, "slots").array_range()) {
        const auto prefix = root + "slots/@" + string(slot, "id") + "/";
        slots.push_back(
            Json::object({{"id", slot.at("id")},
                          {"label", text(project, messages, slot.at("label"), prefix + "label")},
                          {"prompt", text(project, messages, slot.at("prompt"), prefix + "prompt")},
                          {"selectors", map_array(array(slot, "selectors"), selector)}}));
    }
    for (const auto& offer : array(data, "offers").array_range())
        offers.push_back(
            Json::object({{"id", offer.at("id")},
                          {"slotId", offer.at("slotId")},
                          {"selectors", map_array(array(offer, "selectors"), selector)},
                          {"rank", offer.at("rank")},
                          {"primary", offer.at("primary")}}));
    return Json::object(
        {{"id", id},
         {"slots", slots},
         {"bindingOrder", array(data, "bindingOrder")},
         {"actionText", text(project, messages, data.at("actionText"), root + "actionText")},
         {"completedCommandText",
          text(project, messages, data.at("completedCommandText"), root + "completedCommandText")},
         {"offers", offers}});
}

Json layer(const Json& source, bool optional_fields = false)
{
    Json result = Json::object({{"layerId", source.at("layerId")}});
    for (const auto* field : {"offset", "scale", "anchor", "visible"})
        if (!optional_fields || source.contains(field))
            result[field] = source.at(field);
    if (!optional_fields || source.contains("visual"))
        result["visual"] = visual(optional(source, "visual"));
    if (!optional_fields || source.contains("materialApplication"))
        result.merge_or_update(static_cast<const Json&>(
            material_application(optional(source, "materialApplication"))));
    return result;
}

Json character_model_materials(const Json& source)
{
    Json result = Json::object();
    for (const auto& [key, value] : source.object_range()) {
        const auto lowered = material_application(value);
        result[key] = Json::object({{"material", lowered.at("material")},
                                    {"parameters", array(lowered, "materialParameters")},
                                    {"textures", array(lowered, "materialTextures")}});
    }
    return result;
}

Json profile(const Json& source)
{
    if (json_access::value_or(source, "kind", std::string("layered-2d")) == "model-3d") {
        auto result = source;
        result.erase("label");
        result["asset"] = reference(source.at("asset"), "asset");
        for (auto& pose : result.at("poses").array_range()) {
            pose.erase("label");
            if (pose.contains("clipAsset"))
                pose["clipAsset"] = reference(pose.at("clipAsset"), "asset");
        }
        if (source.contains("materialOverrides"))
            result["materialOverrides"] = character_model_materials(source.at("materialOverrides"));
        const auto& automatic = object(source, "automaticAnimations");
        if (optional(automatic, "blink").is_null() && optional(automatic, "speaking").is_null())
            result.erase("automaticAnimations");
        return result;
    }
    Json layers = Json::array(), poses = Json::array();
    for (const auto& item : array(source, "layers").array_range())
        layers.push_back(Json::object({{"id", item.at("id")}, {"role", item.at("role")}}));
    for (const auto& pose : array(source, "poses").array_range())
        poses.push_back(
            Json::object({{"id", pose.at("id")},
                          {"layers", map_array(array(pose, "layers"),
                                               [](const Json& item) { return layer(item); })}}));
    Json result = Json::object({{"id", source.at("id")},
                                {"layers", layers},
                                {"defaultPoseId", source.at("defaultPoseId")},
                                {"poses", poses}});
    if (!array(source, "animationClips").empty()) {
        result["animationClips"] = map_array(array(source, "animationClips"), [](const Json& clip) {
            Json frames = Json::array();
            for (const auto& frame : array(clip, "frames").array_range())
                frames.push_back(Json::object(
                    {{"durationMs", frame.at("durationMs")},
                     {"layers", map_array(array(frame, "layers"),
                                          [](const Json& item) { return layer(item, true); })}}));
            return Json::object(
                {{"id", clip.at("id")}, {"clock", clip.at("clock")}, {"frames", frames}});
        });
    }
    const auto& automatic = object(source, "automaticAnimations");
    if (!optional(automatic, "blink").is_null() || !optional(automatic, "speaking").is_null())
        result["automaticAnimations"] =
            Json::object({{"blink", optional(automatic, "blink")},
                          {"speaking", optional(automatic, "speaking")}});
    return result;
}

Json appearance(const Json& source)
{
    Json profiles = Json::array();
    for (const auto& profile : array(source, "profiles").array_range()) {
        if (!profile.contains("layers")) {
            auto result = profile;
            if (profile.contains("clipAsset"))
                result["clipAsset"] = reference(profile.at("clipAsset"), "asset");
            if (profile.contains("materialOverrides"))
                result["materialOverrides"] =
                    character_model_materials(profile.at("materialOverrides"));
            profiles.push_back(std::move(result));
            continue;
        }
        Json layers = Json::array();
        for (const auto& layer_source : array(profile, "layers").array_range()) {
            Json value = Json::object({{"layerId", layer_source.at("layerId")}});
            if (layer_source.contains("visual"))
                value["visual"] = visual(layer_source.at("visual"));
            if (layer_source.contains("materialApplication"))
                value.merge_or_update(static_cast<const Json&>(
                    material_application(layer_source.at("materialApplication"))));
            if (layer_source.contains("visible"))
                value["visible"] = layer_source.at("visible");
            layers.push_back(std::move(value));
        }
        profiles.push_back(
            Json::object({{"profileId", profile.at("profileId")}, {"layers", layers}}));
    }
    return Json::object({{"id", source.at("id")}, {"profiles", profiles}});
}

Json character_data(const Json& project, const NativeMessageProjection& messages,
                    const std::string& path, const Json& data, bool archetype,
                    bool presentation_only = false)
{
    Json dialogue = data.at("dialogue");
    if (dialogue.contains("speechBlip") && dialogue.at("speechBlip").is_object() &&
        dialogue.at("speechBlip").contains("asset"))
        dialogue["speechBlip"]["asset"] = reference(dialogue.at("speechBlip").at("asset"), "asset");
    Json defaults = Json::object({{"profileId", data.at("defaults").at("profileId")},
                                  {"expressionId", data.at("defaults").at("expressionId")},
                                  {"appearanceId", data.at("defaults").at("appearanceId")}});
    const auto idle = optional(data.at("defaults"), "idleId");
    if (idle.is_string() && !idle.as<std::string>().empty())
        defaults["idleId"] = idle;
    Json result = Json::object(
        {{"displayName",
          presentation_only
              ? Json::object({{"markup", "plain"},
                              {"source", Json::object({{"kind", "inline"}, {"text", ""}})}})
              : label_text(project, messages, data.at("displayName"), path + "/displayName")},
         {"dialogue", std::move(dialogue)},
         {"defaults", defaults},
         {"profiles", map_array(array(data, "profiles"), profile)},
         {"expressions", map_array(array(data, "expressions"), appearance)},
         {"appearances", map_array(array(data, "appearances"), appearance)},
         {"inventories", presentation_only ? Json::array() : array(data, "inventories")}});
    if (!array(data, "gestures").empty()) {
        result["gestures"] = map_array(array(data, "gestures"), [](const Json& gesture) {
            Json profiles = Json::array();
            for (const auto& p : array(gesture, "profiles").array_range()) {
                Json cues = Json::array();
                for (const auto& cue : array(p, "cues").array_range()) {
                    if (cue.at("kind") == "presentation")
                        cues.push_back(Json::object({{"kind", "presentation"},
                                                     {"id", cue.at("id")},
                                                     {"atMs", cue.at("atMs")},
                                                     {"event", cue.at("event")}}));
                    else
                        cues.push_back(Json::object({{"kind", "audio"},
                                                     {"id", cue.at("id")},
                                                     {"atMs", cue.at("atMs")},
                                                     {"asset", reference(cue.at("asset"), "asset")},
                                                     {"gain", cue.at("gain")},
                                                     {"pan", cue.at("pan")}}));
                }
                auto result = p;
                if (p.contains("clipAsset"))
                    result["clipAsset"] = reference(p.at("clipAsset"), "asset");
                result["cues"] = std::move(cues);
                profiles.push_back(std::move(result));
            }
            return Json::object({{"id", gesture.at("id")}, {"profiles", profiles}});
        });
    }
    if (!array(data, "idles").empty()) {
        result["idles"] = map_array(array(data, "idles"), [](const Json& idle) {
            Json result = Json::object({{"id", idle.at("id")},
                                        {"kind", idle.at("kind")},
                                        {"amplitude", idle.at("amplitude")},
                                        {"periodMs", idle.at("periodMs")},
                                        {"clock", idle.at("clock")}});
            if (!array(idle, "profiles").empty()) {
                result["profiles"] = idle.at("profiles");
                for (auto& mapping : result["profiles"].array_range())
                    if (mapping.contains("clipAsset"))
                        mapping["clipAsset"] = reference(mapping.at("clipAsset"), "asset");
            }
            return result;
        });
    }
    if (!archetype) {
        auto state = data.at("initialWorldState");
        state["location"] = location(state.at("location"));
        result["initialWorldState"] = std::move(state);
    }
    return result;
}

Json room_data(const Json& project, const NativeMessageProjection& messages,
               const std::string& path, const Json& data)
{
    Json result = Json::object(
        {{"displayName",
          label_text(project, messages, data.at("displayName"), path + "/displayName")},
         {"description", text(project, messages, data.at("description"), path + "/description")}});
    if (data.contains("reachability")) {
        result["reachability"] = map_array(data.at("reachability"), [](const Json& rule) {
            auto lowered = rule;
            if (rule.at("match").contains("subject"))
                lowered["match"]["subject"] = operand(rule.at("match").at("subject"));
            if (rule.at("match").contains("room"))
                lowered["match"]["room"] = reference(rule.at("match").at("room"), "room");
            if (rule.contains("verbs"))
                lowered["verbs"] = map_array(
                    rule.at("verbs"), [](const Json& verb) { return reference(verb, "verb"); });
            return lowered;
        });
    }
    result["features"] = map_array(array(data, "features"), [&](const Json& f) {
        return feature(project, messages, f, false);
    });
    Json script_hooks = Json::array();
    for (const auto& hook : array(data, "scriptHooks").array_range()) {
        auto exported = string(hook.at("handler"), "export");
        const auto first = exported.find_first_not_of(" \t\r\n");
        const auto last = exported.find_last_not_of(" \t\r\n");
        exported = first == std::string::npos ? "" : exported.substr(first, last - first + 1);
        script_hooks.push_back(Json::object(
            {{"hook", hook.at("hook")},
             {"handler",
              Json::object({{"module", reference(hook.at("handler").at("module"), "script")},
                            {"export", exported}})}}));
    }
    result["scriptHooks"] = script_hooks;
    Json exits = Json::array();
    for (const auto& exit : array(data, "exits").array_range()) {
        Json transition = optional(exit, "transition");
        exits.push_back(
            Json::object({{"id", exit.at("id")},
                          {"label", label_text(project, messages, exit.at("label"),
                                               path + "/exits/@" + string(exit, "id") + "/label")},
                          {"direction", exit.at("direction")},
                          {"target", reference(exit.at("target"), "room")},
                          {"condition", condition(exit.at("condition"))},
                          {"transition", transition.is_null() ? Json(nullptr)
                                                              : navigation_transition(transition)},
                          {"onRejected", Json::array()}}));
    }
    result["exits"] = exits;
    const auto& lifecycle = data.at("lifecycle");
    result["lifecycle"] = Json::object({{"canEnter", condition(lifecycle.at("canEnter"))},
                                        {"canLeave", condition(lifecycle.at("canLeave"))},
                                        {"beforeEnter", Json::array()},
                                        {"afterEnter", Json::array()},
                                        {"beforeLeave", Json::array()},
                                        {"afterLeave", Json::array()},
                                        {"onEnterRejected", Json::array()},
                                        {"onLeaveRejected", Json::array()}});
    return result;
}

Json interactable_data(const Json& project, const NativeMessageProjection& messages,
                       const std::string& path, const Json& data)
{
    const auto& presentation = data.at("presentation");
    Json compiled_presentation =
        material_application(optional(presentation, "materialApplication"));
    compiled_presentation["visual"] = visual(optional(presentation, "visual"));
    compiled_presentation["cursor"] = optional(presentation, "cursor");
    if (presentation.contains("mesh")) {
        compiled_presentation["mesh"] = presentation.at("mesh");
        if (presentation.at("mesh").contains("texture"))
            compiled_presentation["mesh"]["texture"] =
                reference(presentation.at("mesh").at("texture"), "asset");
    }
    compiled_presentation["inputRegions"] =
        map_array(array(presentation, "inputRegions"), [](const Json& region) {
            auto result = hotspot(region, false);
            if (region.contains("alphaMask"))
                result["alphaMask"] = reference(region.at("alphaMask"), "asset");
            return result;
        });
    return Json::object({{"displayName", label_text(project, messages, data.at("displayName"),
                                                    path + "/displayName")},
                         {"stackable", data.at("stackable")},
                         {"stackLimit", optional(data, "stackLimit")},
                         {"features", map_array(array(data, "features"),
                                                [&](const Json& f) {
                                                    return feature(project, messages, f, true);
                                                })},
                         {"inventories", array(data, "inventories")},
                         {"presentation", compiled_presentation}});
}

Json map_data(const Json& project, const NativeMessageProjection& messages, const std::string& id,
              const Json& data)
{
    const auto base = "/maps/" + escape(id) + "/data/";
    const auto& presentation = data.at("presentation");
    Json lowered_presentation =
        Json::object({{"title", optional(presentation, "title").is_null()
                                    ? Json(nullptr)
                                    : text(project, messages, presentation.at("title"),
                                           base + "presentation/title")},
                      {"background", reference(optional(presentation, "background"), "asset")},
                      {"layout", reference(optional(presentation, "layout"), "layout")},
                      {"initialMode", presentation.at("initialMode")}});
    std::map<std::string, std::string> location_ids;
    Json locations = Json::array(), connections = Json::array();
    for (const auto& loc : array(data, "locations").array_range()) {
        location_ids[object(loc.at("room"), "$ref").at("id").as<std::string>()] =
            loc.at("id").as<std::string>();
        Json item = Json::object(
            {{"id", loc.at("id")},
             {"room", reference(loc.at("room"), "room")},
             {"regions", array(loc, "regions")},
             {"label", optional(loc, "label").is_null()
                           ? Json(nullptr)
                           : text(project, messages, loc.at("label"),
                                  base + "locations/@" + string(loc, "id") + "/label")},
             {"icon", reference(optional(loc, "icon"), "asset")},
             {"style", loc.at("style")},
             {"labelAnchor", optional(loc, "labelAnchor")},
             {"connectionAnchor", optional(loc, "connectionAnchor")},
             {"visibility", condition(loc.at("visibility"))},
             {"pickOrder", loc.at("pickOrder")},
             {"logicalOrder", loc.at("logicalOrder")}});
        locations.push_back(std::move(item));
    }
    for (const auto& connection : array(data, "connections").array_range()) {
        Json exits = Json::array();
        for (const auto& exit : array(connection, "exits").array_range())
            exits.push_back(
                Json::object({{"room", Json::object({{"kind", "room"}, {"id", exit.at("room")}})},
                              {"exitId", exit.at("exit")}}));
        const auto& first = connection.at("exits").at(0);
        const auto source_room = first.at("room").as<std::string>();
        std::string target_room;
        const auto& room = object(object(project, "rooms"), source_room);
        for (const auto& exit : array(object(room, "data"), "exits").array_range())
            if (exit.at("id") == first.at("exit")) {
                target_room = object(exit.at("target"), "$ref").at("id").as<std::string>();
                break;
            }
        const auto location_id = [&](const std::string& room_id) {
            auto it = location_ids.find(room_id);
            return it != location_ids.end() ? it->second : std::string{};
        };
        connections.push_back(Json::object(
            {{"id", connection.at("id")},
             {"exits", exits},
             {"sourceLocationId", location_id(source_room)},
             {"targetLocationId", location_id(target_room)},
             {"label", optional(connection, "label").is_null()
                           ? Json(nullptr)
                           : text(project, messages, connection.at("label"),
                                  base + "connections/@" + string(connection, "id") + "/label")},
             {"icon", reference(optional(connection, "icon"), "asset")},
             {"style", connection.at("style")},
             {"visibility", condition(connection.at("visibility"))},
             {"logicalOrder", connection.at("logicalOrder")},
             {"path", array(connection, "path")},
             {"hitRegions", array(connection, "hitRegions")}}));
    }
    return Json::object({{"id", id},
                         {"presentation", lowered_presentation},
                         {"locations", locations},
                         {"connections", connections}});
}

// Roles whose occurrences may override any parameter or texture of the Material.
static bool is_gpu_state_role(const Json& role)
{
    return role == "simulation" || role == "particle-process" || role == "particle-draw";
}

Json material_interfaces(const Json& project, Json* reactive_defaults = nullptr)
{
    // Publish custom uniform declarations used by spatial drivers and
    // ActiveText BBCode spans. Keep unrelated Materials' interfaces unchanged.
    std::map<std::string, std::set<std::string>> driven;
    const auto scan = [&](const auto& self, const Json& node) -> void {
        for (const auto& driver : array(node, "reactiveDrivers").array_range()) {
            if (string(driver, "property") != "materialParameter")
                continue;
            const auto parameter = string(driver, "parameter");
            const auto collect = [&](const Json& owner, const char* key) {
                if (!owner.contains(key))
                    return;
                const auto material = reference(owner.at(key).at("material"), "material");
                driven[material.at("id").as<std::string>()].insert(parameter);
            };
            collect(node, "materialApplication");
            collect(node, "flattenMaterialApplication");
            if (node.contains("mesh"))
                collect(node.at("mesh"), "materialApplication");
            if (node.contains("layoutSurface"))
                collect(node.at("layoutSurface"), "materialApplication");
        }
        for (const auto& child : array(node, "children").array_range())
            self(self, child);
    };
    for (const auto* family : {"stages", "compositions"})
        for (const auto& [id, record] : object(project, family).object_range())
            for (const auto& node : record.at("data").at("nodes").array_range())
                scan(scan, node);
    if (reactive_defaults && driven.empty())
        return Json::array();
    // Use the same generated registry shipped to the native shader compiler.
    // This is immutable build-time input, not an authored or on-disk registry.
    static const Json registry = json_access::parse(authoring::material_registry_json).value();
    Json result = Json::array();
    for (const auto& [id, record] : object(project, "materials").object_range()) {
        std::set<std::string> seen;
        const Json* data = &record.at("data");
        std::vector<const Json*> chain;
        const Json* preset = nullptr;
        while (data) {
            const auto& base = data->at("base");
            const auto kind = string(base, "kind");
            chain.push_back(data);
            if (kind == "preset") {
                const auto name = string(base, "preset");
                for (const auto& candidate : registry.at("presets").array_range())
                    if (candidate.at("id") == name) {
                        preset = &candidate;
                        break;
                    }
                break;
            }
            const auto target = object(base.at("material"), "$ref").at("id").as<std::string>();
            if (!seen.insert(target).second || !object(project, "materials").contains(target))
                break;
            data = &project.at("materials").at(target).at("data");
        }
        if (!preset)
            throw std::runtime_error("at /materials/" + id +
                                     "/data/base: Material runtime interface cannot resolve.");
        Json effective = Json::object();
        const auto& defaults = object(*preset, "defaultParameters");
        for (const auto& [name, param] : defaults.object_range())
            effective[name] = param;
        for (const auto& [name, binding] :
             object(preset->at("shader"), "standardUniforms").object_range()) {
            if (effective.contains(name))
                continue;
            for (const auto& role : registry.at("roles").array_range())
                if (role.at("id") == preset->at("role"))
                    for (const auto& semantic :
                         role.at("standardSemanticAvailability").array_range())
                        if (semantic.at("semantic") == binding)
                            effective[name] = Json::object(
                                {{"type", semantic.at("logicalType")}, {"binding", binding}});
        }
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
            for (const auto& [name, override] : object(**it, "parameters").object_range()) {
                Json merged = object(effective, name);
                merged.merge_or_update(override);
                effective[name] = std::move(merged);
            }
        Json parameters = Json::array();
        std::set<std::string> names;
        for (const auto& [name, value] : defaults.object_range())
            names.insert(name);
        for (const auto& [name, value] :
             object(preset->at("shader"), "standardUniforms").object_range())
            names.insert(name);
        if (preset->at("role") == "active-text" || preset->at("role") == "engine-3d" ||
            preset->at("role") == "postprocess" || is_gpu_state_role(preset->at("role")))
            for (const auto& [name, value] : effective.object_range())
                names.insert(name);
        if (const auto found = driven.find(id); found != driven.end())
            names.insert(found->second.begin(), found->second.end());
        for (const auto& name : names)
            if (effective.contains(name) && effective.at(name).contains("type")) {
                const auto& param = effective.at(name);
                parameters.push_back(
                    Json::object({{"name", name},
                                  {"type", param.at("type")},
                                  {"rendererBinding", optional(param, "binding")}}));
                if (reactive_defaults && driven.contains(id) && driven.at(id).contains(name) &&
                    param.at("type") == "float" && optional(param, "binding").is_null())
                    (*reactive_defaults)[id][name] =
                        param.contains("value") && param.at("value").is_number() ? param.at("value")
                                                                                 : Json(0.0);
            }
        Json interface =
            Json::object({{"id", id}, {"role", preset->at("role")}, {"parameters", parameters}});
        if (preset->at("id") == "engine-3d-mtoon")
            interface["requiresModelVrm"] = true;
        auto shader_sources = preset->at("shader");
        std::optional<std::string> authored_shader_output;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            if ((*it)->contains("shaderOutput") && (*it)->at("shaderOutput").is_string())
                authored_shader_output = (*it)->at("shaderOutput").as<std::string>();
            for (const auto& [name, source] : object(**it, "shader").object_range()) {
                const char* field = name == "vertex"     ? "vertexSource"
                                    : name == "fragment" ? "fragmentSource"
                                                         : "varyingDefinition";
                const auto path = source.at("path").as<std::string>();
                shader_sources[field] = source.at("kind") == "project" ? "project:/" + path : path;
            }
        }
        const bool custom_fragment =
            shader_sources.at("fragmentSource") != preset->at("shader").at("fragmentSource");
        if ((preset->at("role") == "engine-2d" || preset->at("role") == "engine-3d" ||
             preset->at("role") == "particle-draw") &&
            custom_fragment)
            interface["shaderOutput"] = authored_shader_output.value_or("sdr");
        // A custom program's channel list is supplied by compiler reflection;
        // preset capabilities cannot prove which optional samplers it declares.
        if (preset->at("role") == "engine-3d" && shader_sources == preset->at("shader")) {
            interface["modelTextureChannels"] = Json::array();
            const auto& samplers = preset->at("capabilities").at("samplers");
            for (const auto channel : core::model_texture_channels) {
                const auto name = std::string(core::model_texture_channel_name(channel));
                if (json_access::value_or(samplers, "s_" + name, std::string("disabled")) !=
                    "disabled")
                    interface["modelTextureChannels"].push_back(name);
            }
        }
        if (preset->at("role") == "transition" || preset->at("role") == "engine-3d" ||
            is_gpu_state_role(preset->at("role"))) {
            Json textures = Json::object();
            for (auto it = chain.rbegin(); it != chain.rend(); ++it)
                for (const auto& [name, override] : object(**it, "textures").object_range()) {
                    Json merged = object(textures, name);
                    merged.merge_or_update(override);
                    textures[name] = std::move(merged);
                }
            std::set<std::string> texture_assets;
            for (const auto& [_, texture] : textures.object_range()) {
                const auto source = optional(texture, "source");
                if (source.is_null())
                    continue;
                if (source.contains("$ref")) {
                    texture_assets.insert(source.at("$ref").at("id").as<std::string>());
                    continue;
                }
                for (const auto& [asset_id, record] : object(project, "assets").object_range()) {
                    const auto& asset = record.at("data");
                    if (source.contains("uri") &&
                        source.at("uri") == "project:/" + string(object(asset, "source"), "path"))
                        texture_assets.insert(asset_id);
                    if (source.contains("alias"))
                        for (const auto& alias : array(asset, "aliases").array_range())
                            if (alias == source.at("alias"))
                                texture_assets.insert(asset_id);
                }
            }
            interface["textureAssets"] = Json::array();
            for (const auto& asset : texture_assets)
                interface["textureAssets"].push_back(
                    Json::object({{"kind", "asset"}, {"id", asset}}));
        }
        result.push_back(std::move(interface));
    }
    return result;
}

Json archetype_default_data(const std::string& kind)
{
    if (kind == "interactable")
        return Json::object({{"kind", "interactable"},
                             {"displayName", "Interactable"},
                             {"stackable", false},
                             {"stackLimit", nullptr},
                             {"presentation", Json::object({{"visual", nullptr},
                                                            {"materialApplication", nullptr},
                                                            {"cursor", nullptr},
                                                            {"inputRegions", Json::array()}})},
                             {"features", Json::array()},
                             {"inventories", Json::array()}});
    if (kind == "character") {
        return Json::object(
            {{"kind", "character"},
             {"displayName", "Character"},
             {"dialogue", Json::object({{"name", "Character"},
                                        {"nameColor", nullptr},
                                        {"textColor", nullptr},
                                        {"styleClass", ""}})},
             {"defaults", Json::object({{"profileId", "stage"},
                                        {"expressionId", "neutral"},
                                        {"appearanceId", nullptr},
                                        {"idleId", nullptr}})},
             {"profiles",
              Json::array({Json::object(
                  {{"id", "stage"},
                   {"label", "Stage"},
                   {"layers", Json::array({Json::object(
                                  {{"id", "body"}, {"label", "Body"}, {"role", "body"}})})},
                   {"defaultPoseId", "default"},
                   {"animationClips", Json::array()},
                   {"automaticAnimations",
                    Json::object({{"blink", nullptr}, {"speaking", nullptr}})},
                   {"poses", Json::array({Json::object(
                                 {{"id", "default"},
                                  {"label", "Default"},
                                  {"layers", Json::array({Json::object(
                                                 {{"layerId", "body"},
                                                  {"visual", nullptr},
                                                  {"materialApplication", nullptr},
                                                  {"offset", Json::object({{"x", 0}, {"y", 0}})},
                                                  {"scale", 1},
                                                  {"anchor", Json::object({{"x", 0.5}, {"y", 1}})},
                                                  {"visible", true}})})}})})}})})},
             {"expressions",
              Json::array({Json::object(
                  {{"id", "neutral"}, {"label", "Neutral"}, {"profiles", Json::array()}})})},
             {"appearances", Json::array()},
             {"gestures", Json::array()},
             {"idles", Json::array()},
             {"inventories", Json::array()}});
    }
    if (kind == "room")
        return Json::object(
            {{"kind", "room"},
             {"stages",
              Json::array({Json::object({{"inline", Json::object({{"id", "default"},
                                                                  {"space", "canvas-2d"},
                                                                  {"nodes", Json::array()}})}})})},
             {"displayName", "Room"},
             {"description",
              Json::object({{"markup", "active-text"},
                            {"source", Json::object({{"kind", "inline"}, {"text", ""}})}})},
             {"scriptHooks", Json::array()},
             {"exits", Json::array()},
             {"features", Json::array()},
             {"lifecycle", Json::object({{"canEnter", Json::object({{"kind", "always"}})},
                                         {"canLeave", Json::object({{"kind", "always"}})},
                                         {"beforeEnter", Json::array()},
                                         {"afterEnter", Json::array()},
                                         {"beforeLeave", Json::array()},
                                         {"afterLeave", Json::array()},
                                         {"onEnterRejected", Json::array()},
                                         {"onLeaveRejected", Json::array()}})}});
    throw std::runtime_error("Unknown Archetype kind '" + kind + "'.");
}

Json archetype_configuration(const Json& project, const std::string& id,
                             std::set<std::string>& active)
{
    if (!active.insert(id).second)
        throw std::runtime_error("at /archetypes/" + id + ": Archetype inheritance cycle.");
    const auto& record = object(object(project, "archetypes"), id);
    if (record.empty())
        throw std::runtime_error("at /archetypes/" + id + ": Missing Archetype.");
    const auto& data = record.at("data");
    const auto kind = string(data, "instanceKind");
    Json configuration = Json::object({{"traits", Json::array()},
                                       {"defaultProperties", Json::array()},
                                       {"data", archetype_default_data(kind)}});
    if (!optional(data, "base").is_null()) {
        const auto parent = object(data.at("base"), "$ref").at("id").as<std::string>();
        configuration = archetype_configuration(project, parent, active);
        if (string(configuration.at("data"), "kind") != kind)
            throw std::runtime_error("Archetype parent kind differs from child kind.");
    }
    for (const auto& [pointer, value] : object(data, "overrides").object_range()) {
        try {
            if (pointer != "/traits" && pointer != "/defaultProperties" && pointer != "/data" &&
                !pointer.starts_with("/traits/") && !pointer.starts_with("/defaultProperties/") &&
                !pointer.starts_with("/data/"))
                throw std::runtime_error("Disallowed override root.");
            jsoncons::jsonpointer::replace(configuration, pointer, value, true);
        } catch (const std::exception&) {
            throw std::runtime_error("at /archetypes/" + id + "/data/overrides: Invalid '" +
                                     pointer + "' override.");
        }
    }
    active.erase(id);
    return configuration;
}

Json effective_record(const Json& project, const std::string& kind, const Json& record,
                      Json* inherited_properties = nullptr)
{
    const auto& archetype = optional(record, "archetype");
    if (archetype.is_null()) {
        if (inherited_properties)
            *inherited_properties = Json::array();
        return record;
    }
    const auto id = object(archetype, "$ref").at("id").as<std::string>();
    std::set<std::string> active;
    Json configuration = archetype_configuration(project, id, active);
    const auto instance_kind = string(configuration.at("data"), "kind");
    if (instance_kind != kind)
        throw std::runtime_error("Instance Archetype kind mismatch.");
    for (const auto& [pointer, value] : object(record, "archetypeOverrides").object_range())
        jsoncons::jsonpointer::replace(configuration, pointer, value, true);
    if (inherited_properties)
        *inherited_properties = configuration.at("defaultProperties");
    Json effective = record;
    effective["data"] = configuration.at("data");
    if (kind == "character")
        effective["data"]["initialWorldState"] = record.at("data").at("initialWorldState");
    Json traits = array(configuration, "traits");
    for (const auto& local : array(record, "traits").array_range())
        if (std::find(traits.array_range().begin(), traits.array_range().end(), local) ==
            traits.array_range().end())
            traits.push_back(local);
    effective["traits"] = std::move(traits);
    if (kind == "interactable") {
        Json defaults = configuration.at("defaultProperties");
        for (const auto& local : array(record, "defaultProperties").array_range()) {
            auto it = std::find_if(defaults.array_range().begin(), defaults.array_range().end(),
                                   [&](const Json& p) { return p.at("id") == local.at("id"); });
            if (it != defaults.array_range().end())
                *it = local;
            else
                defaults.push_back(local);
        }
        effective["defaultProperties"] = std::move(defaults);
    }
    return effective;
}

Json archetype_definition(const Json& project, const NativeMessageProjection& messages,
                          const std::string& id, const Json& record)
{
    std::set<std::string> active;
    const auto configuration = archetype_configuration(project, id, active);
    const auto kind = string(record.at("data"), "instanceKind");
    Json identity = Json::object(
        {{"traits", sorted_strings(array(configuration, "traits"))},
         {"propertyAssignments", Json::array()},
         {"properties", map_array(array(configuration, "defaultProperties"), [&](const Json& prop) {
              return owner_contract(project, messages, prop, true);
          })}});
    for (const auto& prop : array(configuration, "defaultProperties").array_range())
        if (prop.contains("defaultValue"))
            identity["propertyAssignments"].push_back(Json::object(
                {{"propertyId", prop.at("id")},
                 {"value", property_value(project, messages, prop.at("defaultValue"))}}));
    const std::string path = "/archetypes/" + escape(id) + "/configuration";
    Json lowered;
    if (kind == "room")
        lowered = room_data(project, messages, path, configuration.at("data"));
    else if (kind == "character")
        lowered = character_data(project, messages, path, configuration.at("data"), true);
    else
        lowered = interactable_data(project, messages, path, configuration.at("data"));
    lowered.merge_or_update(identity);
    return Json::object({{"id", id}, {"instanceKind", kind}, {"configuration", lowered}});
}

Json property_contracts(const Json& project, const NativeMessageProjection& messages,
                        const Json& inherited, const Json& local)
{
    Json result = Json::array();
    std::map<std::string, Json> inherited_by_id;
    std::set<std::string> local_ids;
    for (const auto& p : inherited.array_range())
        inherited_by_id[string(p, "id")] = p;
    for (const auto& p : local.array_range())
        local_ids.insert(string(p, "id"));
    for (const auto& p : inherited.array_range())
        if (!local_ids.contains(string(p, "id")))
            result.push_back(owner_contract(project, messages, p, true));
    for (const auto& p : local.array_range()) {
        auto found = inherited_by_id.find(string(p, "id"));
        Json merged = found == inherited_by_id.end() ? p : found->second;
        merged.merge_or_update(p);
        result.push_back(owner_contract(project, messages, merged, found != inherited_by_id.end()));
    }
    return result;
}

struct EffectiveProperty {
    std::string id;
    Json contract;
    Json default_value;
    bool has_default = false;
    std::string source;
};

using EffectiveProperties = std::vector<EffectiveProperty>;

EffectiveProperty* property_by_id(EffectiveProperties& properties, const std::string& id)
{
    for (auto& property : properties)
        if (property.id == id)
            return &property;
    return nullptr;
}

bool compatible_property(const Json& a, const Json& b)
{
    return optional(a, "type") == optional(b, "type") &&
           optional(a, "nullable") == optional(b, "nullable") &&
           array(a, "enumValues") == array(b, "enumValues");
}

EffectiveProperties trait_properties(const Json& project, const Json& trait_ids,
                                     const std::string& owner_kind = "interactable")
{
    EffectiveProperties result;
    for (const auto& trait_id : trait_ids.array_range()) {
        const auto& trait = object(object(project, "traits"), trait_id.as<std::string>());
        const auto& kinds = array(trait, "ownerKinds");
        if (std::find(kinds.array_range().begin(), kinds.array_range().end(), Json(owner_kind)) ==
            kinds.array_range().end())
            continue;
        for (const auto& property : array(trait, "properties").array_range()) {
            const auto id = string(property, "id");
            auto* existing = property_by_id(result, id);
            if (!existing) {
                result.push_back({id, property, optional(property, "defaultValue"),
                                  property.contains("defaultValue"), "trait"});
                continue;
            }
            if (!compatible_property(existing->contract, property))
                continue;
            if (!existing->has_default && property.contains("defaultValue")) {
                existing->has_default = true;
                existing->default_value = property.at("defaultValue");
            } else if (existing->has_default && property.contains("defaultValue") &&
                       existing->default_value != property.at("defaultValue")) {
                existing->has_default = false;
                existing->default_value = nullptr;
            }
        }
    }
    return result;
}

EffectiveProperties effective_definition_properties(const Json& project, const std::string& id)
{
    const auto& record = object(object(project, "interactables"), id);
    if (record.empty())
        return {};
    const auto effective = effective_record(project, "interactable", record);
    auto result = trait_properties(project, array(effective, "traits"));
    const auto& archetype = optional(record, "archetype");
    if (!archetype.is_null()) {
        std::set<std::string> active;
        const auto inherited = archetype_configuration(
            project, object(archetype, "$ref").at("id").as<std::string>(), active);
        for (const auto& prop : array(inherited, "defaultProperties").array_range()) {
            const auto id = string(prop, "id");
            auto* existing = property_by_id(result, id);
            if (existing && !compatible_property(existing->contract, prop))
                continue;
            EffectiveProperty replacement{id, prop, optional(prop, "defaultValue"),
                                          prop.contains("defaultValue"), "archetype"};
            if (!replacement.has_default && existing && existing->has_default) {
                replacement.has_default = true;
                replacement.default_value = existing->default_value;
            }
            if (existing)
                *existing = std::move(replacement);
            else
                result.push_back(std::move(replacement));
        }
    }
    for (const auto& prop : array(record, "defaultProperties").array_range()) {
        const auto id = string(prop, "id");
        auto* existing = property_by_id(result, id);
        EffectiveProperty replacement{id, prop, optional(prop, "defaultValue"),
                                      prop.contains("defaultValue"), "definition"};
        if (!replacement.has_default && existing && existing->has_default) {
            replacement.has_default = true;
            replacement.default_value = existing->default_value;
        }
        if (existing)
            *existing = std::move(replacement);
        else
            result.push_back(std::move(replacement));
    }
    return result;
}

EffectiveProperties effective_instance_properties(const Json& project, const Json& instance,
                                                  const EffectiveProperties& definition)
{
    const auto definition_id = object(instance.at("definition"), "$ref").at("id").as<std::string>();
    const auto& record = object(object(project, "interactables"), definition_id);
    Json traits = array(effective_record(project, "interactable", record), "traits");
    for (const auto& remove : array(instance.at("traits"), "remove").array_range())
        traits.erase(std::remove(traits.array_range().begin(), traits.array_range().end(), remove),
                     traits.array_range().end());
    for (const auto& add : array(instance.at("traits"), "add").array_range())
        if (std::find(traits.array_range().begin(), traits.array_range().end(), add) ==
            traits.array_range().end())
            traits.push_back(add);
    auto result = trait_properties(project, traits);
    for (const auto& p : definition) {
        if (p.source == "trait")
            continue;
        auto* existing = property_by_id(result, p.id);
        if (existing)
            *existing = p;
        else
            result.push_back(p);
    }
    for (const auto& local : array(instance, "localProperties").array_range()) {
        const auto id = string(local, "id");
        if (!property_by_id(result, id))
            result.push_back({id, local, optional(local, "value"), true, "local"});
    }
    return result;
}

Json compiled_instance(const Json& project, const NativeMessageProjection& messages,
                       const std::string& id, const Json& instance,
                       const std::map<std::string, EffectiveProperties>& definition_properties)
{
    Json result = Json::object(
        {{"id", id},
         {"definition", reference(instance.at("definition"), "interactable-definition")},
         {"location", location(instance.at("location"))},
         {"enabled", instance.at("enabled")},
         {"visible", instance.at("visible")},
         {"quantity", instance.at("quantity")},
         {"traitAdds", sorted_strings(array(instance.at("traits"), "add"))},
         {"traitRemoves", sorted_strings(array(instance.at("traits"), "remove"))}});
    Json property_overrides = Json::array(), local = Json::array();
    const auto definition_id = object(instance.at("definition"), "$ref").at("id").as<std::string>();
    const auto it = definition_properties.find(definition_id);
    const auto effective = effective_instance_properties(
        project, instance, it != definition_properties.end() ? it->second : EffectiveProperties{});
    std::set<std::string> defined;
    for (const auto& property : effective)
        if (property.source != "local")
            defined.insert(property.id);
    for (const auto& prop : array(instance, "localProperties").array_range()) {
        const auto property_id = string(prop, "id");
        if (defined.contains(property_id))
            property_overrides.push_back(
                Json::object({{"propertyId", prop.at("id")},
                              {"value", property_value(project, messages, prop.at("value"))}}));
        else {
            Json contract = owner_contract(project, messages, prop, false);
            contract["value"] = property_value(project, messages, prop.at("value"));
            local.push_back(std::move(contract));
        }
    }
    std::sort(property_overrides.array_range().begin(), property_overrides.array_range().end(),
              [](const Json& a, const Json& b) {
                  return a.at("propertyId").as<std::string>() <
                         b.at("propertyId").as<std::string>();
              });
    result["propertyOverrides"] = property_overrides;
    result["localProperties"] = local;
    const auto& material = instance.at("materialApplication");
    if (!optional(material, "material").is_null())
        result["materialOverride"] = reference(material.at("material"), "material");
    result.merge_or_update(static_cast<const Json&>(material_overrides(material)));
    Json features = Json::array();
    for (const auto& override : array(instance, "featureOverrides").array_range()) {
        Json properties = Json::array();
        for (const auto& prop : array(override, "properties").array_range())
            properties.push_back(
                Json::object({{"propertyId", prop.at("propertyId")},
                              {"value", property_value(project, messages, prop.at("value"))}}));
        std::sort(properties.array_range().begin(), properties.array_range().end(),
                  [](const Json& a, const Json& b) {
                      return a.at("propertyId").as<std::string>() <
                             b.at("propertyId").as<std::string>();
                  });
        features.push_back(
            Json::object({{"featureId", override.at("featureId")},
                          {"traitAdds", sorted_strings(array(override.at("traits"), "add"))},
                          {"traitRemoves", sorted_strings(array(override.at("traits"), "remove"))},
                          {"propertyOverrides", properties}}));
    }
    result["featureOverrides"] = features;
    return result;
}
} // namespace

Json lower_stage_motion_track(const Json& value)
{
    if (value.is_null())
        return nullptr;
    if (string(value, "kind") == "record")
        return Json::object(
            {{"kind", "record"}, {"id", string(object(value.at("track"), "$ref"), "id")}});
    return Json::object({{"kind", "inline"}, {"id", string(value, "id")}});
}

Json lower_focused_character_definition(const Json& admitted_project,
                                        const NativeMessageProjection& messages,
                                        const std::string& id)
{
    const auto& project = messages.lowered_project;
    const auto& record = project.at("characters").at(id);
    const Json effective = effective_record(project, "character", record);
    Json item = Json::object({{"id", id},
                              {"traits", Json::array()},
                              {"propertyAssignments", Json::array()},
                              {"properties", Json::array()}});
    item.merge_or_update(static_cast<const Json&>(
        character_data(admitted_project, messages, "/characters/" + escape(id) + "/data",
                       effective.at("data"), false, true)));
    return item;
}

Json lower_shared_authoring_project(const Json& admitted_project,
                                    const NativeMessageProjection& messages)
{
    const Json& project = messages.lowered_project;
    Json definitions = Json::object({{"characters", Json::array()},
                                     {"rooms", Json::array()},
                                     {"interactables", Json::array()},
                                     {"verbs", Json::array()},
                                     {"interactions", Json::array()},
                                     {"scenes", Json::array()},
                                     {"dialogues", Json::array()},
                                     {"maps", Json::array()}});
    std::map<std::string, EffectiveProperties> definition_properties;
    for (const auto& [id, record] : object(project, "characters").object_range()) {
        Json inherited;
        const Json effective = effective_record(project, "character", record, &inherited);
        Json item = property_base(project, messages, id, effective);
        item["properties"] =
            property_contracts(project, messages, inherited, array(record, "localProperties"));
        item.merge_or_update(static_cast<const Json&>(
            character_data(admitted_project, messages, "/characters/" + escape(id) + "/data",
                           effective.at("data"), false)));
        definitions["characters"].push_back(std::move(item));
    }
    for (const auto& [id, record] : object(project, "rooms").object_range()) {
        Json inherited;
        const Json effective = effective_record(project, "room", record, &inherited);
        Json item = property_base(project, messages, id, effective);
        item["properties"] =
            property_contracts(project, messages, inherited, array(record, "localProperties"));
        item.merge_or_update(static_cast<const Json&>(room_data(
            admitted_project, messages, "/rooms/" + escape(id) + "/data", effective.at("data"))));
        definitions["rooms"].push_back(std::move(item));
    }
    for (const auto& [id, record] : object(project, "interactables").object_range()) {
        const auto effective = effective_record(project, "interactable", record);
        Json item = Json::object({{"id", id},
                                  {"traits", sorted_strings(array(effective, "traits"))},
                                  {"propertyAssignments", Json::array()}});
        auto effective_properties = effective_definition_properties(project, id);
        item["properties"] = Json::array();
        for (const auto& prop : effective_properties)
            if (prop.source != "trait") {
                Json compiled = owner_contract(admitted_project, messages, prop.contract, false);
                if (prop.has_default)
                    compiled["defaultValue"] =
                        property_value(admitted_project, messages, prop.default_value);
                item["properties"].push_back(std::move(compiled));
            }
        definition_properties[id] = std::move(effective_properties);
        item.merge_or_update(static_cast<const Json&>(
            interactable_data(admitted_project, messages, "/interactables/" + escape(id) + "/data",
                              effective.at("data"))));
        definitions["interactables"].push_back(std::move(item));
    }
    for (const auto& [id, record] : object(project, "verbs").object_range())
        definitions["verbs"].push_back(verb(admitted_project, messages, id, record.at("data")));
    for (const auto& [id, record] : object(project, "interactions").object_range())
        definitions["interactions"].push_back(Json::object({{"id", id}}));
    for (const auto& [id, record] : object(project, "scenes").object_range())
        definitions["scenes"].push_back(scene(admitted_project, messages, id, record.at("data")));
    for (const auto& [id, record] : object(project, "dialogues").object_range())
        definitions["dialogues"].push_back(
            dialogue(admitted_project, messages, id, record.at("data")));
    for (const auto& [id, record] : object(project, "maps").object_range())
        definitions["maps"].push_back(map_data(admitted_project, messages, id, record.at("data")));

    Json compiled_properties = properties(admitted_project, messages);
    Json instances = Json::array();
    for (const auto& [id, value] : object(project, "interactableInstances").object_range()) {
        Json lowered =
            compiled_instance(admitted_project, messages, id, value, definition_properties);
        const auto definition_id =
            object(value.at("definition"), "$ref").at("id").as<std::string>();
        for (const auto& prop : effective_instance_properties(
                 project, value, definition_properties.at(definition_id))) {
            Json identity = owner_contract(admitted_project, messages, prop.contract, false);
            identity["owner"] = Json::object(
                {{"kind", "interactable"},
                 {"interactable", Json::object({{"kind", "interactable"}, {"id", id}})}});
            identity["scope"] = "identity";
            compiled_properties.push_back(std::move(identity));
        }
        instances.push_back(std::move(lowered));
    }
    const auto global_properties = lower_authoring_global_properties(admitted_project, messages);
    for (const auto& property : global_properties.array_range())
        compiled_properties.push_back(property);
    Json compiled_archetypes = Json::array();
    for (const auto& [id, record] : object(project, "archetypes").object_range())
        compiled_archetypes.push_back(archetype_definition(admitted_project, messages, id, record));

    bool project_inventory = false, player_operand = false;
    const std::function<void(const Json&)> scan = [&](const Json& value) {
        if (value.is_array()) {
            for (const auto& item : value.array_range())
                scan(item);
        } else if (value.is_object()) {
            if (optional(value, "kind") == "player-inventory") {
                project_inventory = true;
                player_operand = true;
            }
            // Authored project-owned references are normalized to the
            // canonical player Inventory by inventory(), regardless of the
            // authored inventoryId spelling.
            if (!optional(value, "inventoryId").is_null() &&
                string(object(value, "owner"), "kind") == "project")
                project_inventory = true;
            for (const auto& [key, item] : value.object_range())
                scan(item);
        }
    };
    scan(project);
    Json compiled_settings = settings(admitted_project, messages);
    if (player_operand)
        compiled_settings["inventory"]["playerInventory"] = "player";
    Json result = Json::object(
        {{"project", project.at("project")},
         {"settings", compiled_settings},
         {"properties", compiled_properties},
         {"traits", traits(admitted_project, messages)},
         {"archetypes", compiled_archetypes},
         {"inventories",
          project_inventory
              ? Json::array({Json::object({{"id", "player"}, {"label", "Player Inventory"}})})
              : Json::array()},
         {"interactableInstances", instances},
         {"definitions", definitions},
         {"resources", Json::object({{"layouts", layouts(admitted_project, messages)},
                                     {"materialInterfaces", material_interfaces(project)}})}});
    if (project.contains("profiles"))
        result["profiles"] = project.at("profiles");
    if (project.contains("inputActions"))
        result["inputActions"] = project.at("inputActions");
    if (project.contains("unlocks")) {
        Json unlocks = Json::object();
        for (const auto& [id, definition] : project.at("unlocks").object_range()) {
            Json entry = Json::object({{"kind", definition.at("kind")}});
            for (const auto* field : {"title", "description"})
                if (definition.contains(field))
                    entry[field] = lower_authoring_message_value(admitted_project, messages,
                                                                 definition.at(field));
            if (definition.contains("asset"))
                entry["asset"] = reference(definition.at("asset"), "asset");
            unlocks[id] = std::move(entry);
        }
        result["unlocks"] = std::move(unlocks);
    }
    if (project.contains("profileProperties")) {
        Json properties = Json::object();
        for (const auto& [id, shape] : project.at("profileProperties").object_range())
            properties[id] = state_shape(shape);
        result["profileProperties"] = std::move(properties);
    }
    return result;
}

Json effective_room_authoring_data(const Json& project, const std::string& id, bool archetype)
{
    if (archetype) {
        std::set<std::string> active;
        return archetype_configuration(project, id, active).at("data");
    }
    return effective_record(project, "room", object(project.at("rooms"), id)).at("data");
}

Json lower_subject_selector(const Json& source) { return selector(source); }
Json effective_focused_authoring_record(const Json& project, const std::string& collection,
                                        const std::string& id)
{
    if (collection != "rooms" && collection != "characters" && collection != "interactables")
        throw std::runtime_error("Unsupported focused Archetype instance collection.");
    return effective_record(project, collection.substr(0, collection.size() - 1),
                            project.at(collection).at(id));
}

Json lower_focused_material_interfaces(const Json& project) { return material_interfaces(project); }

Json lower_focused_material_application(const Json& application)
{
    auto result = material_application(application);
    result["materialId"] =
        result.at("material").is_null() ? Json(nullptr) : result.at("material").at("id");
    result.erase("material");
    if (!result.contains("materialParameters"))
        result["materialParameters"] = Json::array();
    if (!result.contains("materialTextures"))
        result["materialTextures"] = Json::array();
    return result;
}

Json focused_room_property_value(const Json& project, const std::string& collection,
                                 const std::string& id, const std::string& property_id)
{
    const auto scalar = [](const Json& value) -> Json {
        return value.is_bool() || value.is_number() || value.is_string()
                   ? Json(Json::object({{"kind", "value"}, {"value", value}}))
                   : Json(Json::object({{"kind", "missing"}}));
    };
    const Json missing = Json::object({{"kind", "missing"}});
    if (collection == "interactables" && object(project, "interactableInstances").contains(id)) {
        const auto& instance = project.at("interactableInstances").at(id);
        const auto definition_id = instance.at("definition").at("$ref").at("id").as<std::string>();
        auto properties = effective_instance_properties(
            project, instance, effective_definition_properties(project, definition_id));
        const auto* property = property_by_id(properties, property_id);
        if (!property)
            return missing;
        for (const auto& local : array(instance, "localProperties").array_range())
            if (local.at("id") == property_id && !local.at("value").is_null())
                return scalar(local.at("value"));
        return property->has_default ? scalar(property->default_value) : missing;
    }
    if (!object(project, collection).contains(id))
        return missing;
    auto record = project.at(collection).at(id);
    if (collection == "rooms" || collection == "characters" || collection == "interactables")
        record = effective_focused_authoring_record(project, collection, id);
    for (const auto& local : array(record, "localProperties").array_range())
        if (local.at("id") == property_id)
            return scalar(local.at("value"));
    for (const auto& trait_id : array(record, "traits").array_range())
        for (const auto& property :
             array(object(object(project, "traits"), trait_id.as<std::string>()), "properties")
                 .array_range())
            if (property.at("id") == property_id && property.contains("defaultValue"))
                return scalar(property.at("defaultValue"));
    return missing;
}

Json lower_focused_controller_queries(const Json& project)
{
    Json queries = Json::object({{"variables", Json::array()},
                                 {"definitions", Json::array()},
                                 {"properties", Json::array()},
                                 {"interactableLocations", Json::array()},
                                 {"characterLocations", Json::array()}});
    for (const auto& [id, record] : object(project, "variables").object_range()) {
        const auto& data = record.at("data");
        if (data.at("type") != "message")
            queries["variables"].push_back(
                Json::object({{"id", id}, {"type", data.at("type")}, {"value", data.at("value")}}));
    }
    const auto append_properties = [&](const std::string& kind, const std::string& id,
                                       const auto& values) {
        for (const auto& [property, value] : values) {
            Json result = Json::object({{"kind", "missing"}});
            if (value &&
                (value->is_null() || value->is_bool() || value->is_number() || value->is_string()))
                result = Json::object({{"kind", "value"}, {"value", *value}});
            queries["properties"].push_back(Json::object({{"ownerKind", kind},
                                                          {"ownerId", id},
                                                          {"propertyId", property},
                                                          {"result", std::move(result)}}));
        }
    };
    for (const auto* family : {"rooms", "characters", "interactables", "scenes", "dialogues",
                               "verbs", "interactions", "maps"}) {
        for (const auto& [id, record] : object(project, family).object_range()) {
            const std::string collection(family);
            Json name = optional(record.at("data"), "displayName");
            if (collection == "rooms" || collection == "characters" ||
                collection == "interactables") {
                try {
                    Json inherited;
                    const auto kind = collection.substr(0, collection.size() - 1);
                    const auto effective = effective_record(project, kind, record, &inherited);
                    name = optional(effective.at("data"), "displayName");
                    if (kind != "interactable") {
                        std::map<std::string, std::optional<Json>> values;
                        for (const auto& property :
                             trait_properties(project, array(effective, "traits"), kind))
                            values[property.id] = property.has_default
                                                      ? std::optional{property.default_value}
                                                      : std::nullopt;
                        for (const auto& property : inherited.array_range())
                            if (property.contains("defaultValue"))
                                values[string(property, "id")] = property.at("defaultValue");
                            else
                                values.try_emplace(string(property, "id"), std::nullopt);
                        for (const auto& property : array(record, "localProperties").array_range())
                            if (property.contains("value"))
                                values[string(property, "id")] = property.at("value");
                            else
                                values.try_emplace(string(property, "id"), std::nullopt);
                        append_properties(kind, id, values);
                    }
                    if (kind == "character")
                        queries["characterLocations"].push_back(Json::object(
                            {{"characterId", id},
                             {"location",
                              location(
                                  effective.at("data").at("initialWorldState").at("location"))}}));
                } catch (const std::exception&) {
                    // Unresolvable query-only configuration does not admit
                    // entity state or invalidate an unrelated focused Stage.
                    continue;
                }
            }
            queries["definitions"].push_back(
                Json::object({{"collection", collection},
                              {"id", id},
                              {"displayName", name.is_string() ? name : Json(nullptr)}}));
        }
    }
    for (const auto& [id, instance] : object(project, "interactableInstances").object_range()) {
        try {
            const auto definition =
                object(instance.at("definition"), "$ref").at("id").as<std::string>();
            if (!object(project, "interactables").contains(definition))
                continue;
            const auto properties = effective_instance_properties(
                project, instance, effective_definition_properties(project, definition));
            std::map<std::string, std::optional<Json>> values;
            for (const auto& property : properties)
                values[property.id] =
                    property.has_default ? std::optional{property.default_value} : std::nullopt;
            for (const auto& property : array(instance, "localProperties").array_range())
                if (property.contains("value"))
                    values[string(property, "id")] = property.at("value");
            append_properties("interactable", id, values);
            queries["interactableLocations"].push_back(Json::object(
                {{"interactableId", id}, {"location", location(instance.at("location"))}}));
        } catch (const std::exception&) {
            continue;
        }
    }
    return queries;
}

Json lower_focused_layout_resources(const Json& project, const NativeMessageProjection& messages)
{
    return layouts(project, messages);
}

Json lower_spatial_composition_value(Json value)
{
    if (value.is_object() && value.contains("$ref")) {
        const auto& collection = value.at("$ref").at("collection");
        for (const auto& [family, kind] :
             {std::pair{"assets", "asset"}, std::pair{"animations", "animation"},
              std::pair{"materials", "material"}, std::pair{"motion-tracks", "motion-track"}})
            if (collection == family) {
                return reference(value, kind);
            }
    }
    return value;
}

void lower_expression_weight(const Json& source, Json& result)
{
    const auto weight = optional(source, "weight");
    if (!weight.is_number())
        return;
    const auto expression = optional(source, "expressionId");
    if (expression.is_string() && weight.as<double>() == 1.0)
        return;
    result["weight"] = weight;
}

Json lower_typography(const Json& typography)
{
    Json result = typography;
    for (auto& entry : result["fontFamilies"].object_range()) {
        auto& family = entry.value();
        for (const auto* field : {"regular", "bold", "italic", "boldItalic"})
            if (family.contains(field))
                family[field] = reference(family.at(field), "asset");
    }
    for (auto& entry : result["styles"].object_range()) {
        auto& style = entry.value();
        if (style.contains("speechBlip") && style.at("speechBlip").is_object() &&
            style.at("speechBlip").contains("asset"))
            style["speechBlip"]["asset"] = reference(style.at("speechBlip").at("asset"), "asset");
        if (!style.contains("material"))
            continue;
        const auto lowered = material_application(style.at("material"));
        style["material"] = Json::object({{"material", lowered.at("material")},
                                          {"parameters", array(lowered, "materialParameters")},
                                          {"textures", array(lowered, "materialTextures")}});
    }
    return result;
}

core::ModelBinding decode_authoring_model_binding(const Json& value)
{
    using namespace core;
    const auto selector = [](const Json& raw) {
        ModelNameSelector result{raw.at("name").as<std::string>(), {}};
        if (raw.contains("occurrence"))
            result.occurrence = raw.at("occurrence").as<std::uint32_t>();
        return result;
    };
    ModelBinding result;
    result.key = value.at("bindingKey").as<std::string>();
    if (value.contains("sourceRevision"))
        result.source_revision = value.at("sourceRevision").as<std::string>();
    if (value.at("kind") == "node") {
        ModelNodeSelector node{selector(value.at("scene")), {}};
        for (const auto& part : value.at("path").array_range())
            node.path.push_back(selector(part));
        result.selector = std::move(node);
    } else if (value.at("kind") == "clip") {
        result.selector = ModelClipSelector{selector(value.at("clip"))};
    } else if (value.at("kind") == "morph") {
        const auto& raw = value.at("target");
        ModelMorphSelector morph{json_access::value_or(raw, "name", std::string(""))};
        if (raw.contains("mesh"))
            morph.mesh = raw.at("mesh").as<std::uint32_t>();
        if (raw.contains("node"))
            morph.node = raw.at("node").as<std::uint32_t>();
        if (raw.contains("ordinal"))
            morph.ordinal = raw.at("ordinal").as<std::uint32_t>();
        result.selector = std::move(morph);
    } else {
        result.selector = ModelMaterialSelector{selector(value.at("sourceMaterial"))};
    }
    return result;
}

namespace {
constexpr std::array<char, 8> prepared_model_prep_cache_magic = {'N', 'T', 'M', 'P',
                                                                 'R', 'E', 'P', '1'};
constexpr std::size_t prepared_model_prep_cache_max_bytes = 256 * 1024 * 1024;
constexpr std::uint32_t prepared_model_prep_cache_max_count = 1'000'000;

std::optional<std::string> pinned_model_prep_cache_key(const Json& data, const Json& revisions)
{
    if (!data.is_object() || !data.contains("source") || !data.at("source").is_object() ||
        !data.at("source").contains("path") || !data.at("source").at("path").is_string())
        return std::nullopt;
    const auto relative = data.at("source").at("path").as<std::string>();
    const auto* source_rev = json_access::member(revisions, relative);
    if (!source_rev || !source_rev->is_string())
        return std::nullopt;
    Json dep_revisions = Json::object();
    if (const auto* deps = json_access::member(data, "modelDependencies");
        deps && deps->is_array()) {
        for (const auto& dep : deps->array_range()) {
            if (!dep.is_string())
                return std::nullopt;
            const auto dep_path = dep.as<std::string>();
            const auto* dep_rev = json_access::member(revisions, dep_path);
            if (!dep_rev || !dep_rev->is_string())
                return std::nullopt;
            dep_revisions[dep_path] = *dep_rev;
        }
    }
    const Json payload = Json::object({
        {"schema", "noveltea.private.prepared-model-prep-cache.v1"},
        {"ozz",
#if NOVELTEA_ENABLE_OZZ_ANIMATION
         true
#else
         false
#endif
        },
        {"asset", data},
        {"sourceRevision", *source_rev},
        {"dependencyRevisions", std::move(dep_revisions)},
    });
    const auto dumped = json_access::dump(payload);
    return core::sha256_hex(std::as_bytes(std::span(dumped)));
}

struct PrepCacheWriter {
    std::vector<std::byte> out;

    void write_raw(const void* data, std::size_t n)
    {
        if (n == 0)
            return;
        const auto offset = out.size();
        out.resize(offset + n);
        std::memcpy(out.data() + offset, data, n);
    }

    void u8(std::uint8_t v) { write_raw(&v, sizeof(v)); }
    void boolean(bool v) { u8(v ? 1u : 0u); }
    void u32(std::uint32_t v) { write_raw(&v, sizeof(v)); }
    void f32(float v) { write_raw(&v, sizeof(v)); }

    void str(std::string_view s)
    {
        u32(static_cast<std::uint32_t>(s.size()));
        write_raw(s.data(), s.size());
    }

    void bytes(std::span<const std::byte> b)
    {
        u32(static_cast<std::uint32_t>(b.size()));
        write_raw(b.data(), b.size());
    }

    void u32_vec(const std::vector<std::uint32_t>& v)
    {
        u32(static_cast<std::uint32_t>(v.size()));
        if (!v.empty())
            write_raw(v.data(), v.size() * sizeof(std::uint32_t));
    }

    void f32_vec(const std::vector<float>& v)
    {
        u32(static_cast<std::uint32_t>(v.size()));
        if (!v.empty())
            write_raw(v.data(), v.size() * sizeof(float));
    }

    void opt_u32(const std::optional<std::uint32_t>& v)
    {
        boolean(v.has_value());
        if (v)
            u32(*v);
    }

    void opt_f32(const std::optional<float>& v)
    {
        boolean(v.has_value());
        if (v)
            f32(*v);
    }

    void diagnostic(const core::Diagnostic& d, int depth = 0)
    {
        str(d.code);
        str(d.message);
        u8(static_cast<std::uint8_t>(d.severity));
        str(d.source_path);
        str(d.json_pointer);
        if (depth >= 16) {
            u32(0);
            return;
        }
        u32(static_cast<std::uint32_t>(d.causes.size()));
        for (const auto& cause : d.causes)
            diagnostic(cause, depth + 1);
    }
};

struct PrepCacheReader {
    std::span<const std::byte> in;
    std::size_t pos = 0;
    bool ok = true;

    bool read_raw(void* dst, std::size_t n)
    {
        if (!ok || n > in.size() - pos) {
            ok = false;
            return false;
        }
        if (n > 0)
            std::memcpy(dst, in.data() + pos, n);
        pos += n;
        return true;
    }

    std::uint8_t u8()
    {
        std::uint8_t v = 0;
        read_raw(&v, sizeof(v));
        return v;
    }

    bool boolean()
    {
        const auto v = u8();
        if (v > 1)
            ok = false;
        return v == 1;
    }

    std::uint32_t u32()
    {
        std::uint32_t v = 0;
        read_raw(&v, sizeof(v));
        return v;
    }

    float f32()
    {
        float v = 0;
        read_raw(&v, sizeof(v));
        return v;
    }

    std::uint32_t count(std::uint32_t limit = prepared_model_prep_cache_max_count)
    {
        const auto n = u32();
        if (n > limit) {
            ok = false;
            return 0;
        }
        return n;
    }

    std::string str(std::uint32_t limit = 4 * 1024 * 1024)
    {
        const auto n = count(limit);
        if (!ok || n > in.size() - pos) {
            ok = false;
            return {};
        }
        std::string s(n, '\0');
        if (n > 0)
            read_raw(s.data(), n);
        return s;
    }

    std::span<const std::byte> bytes_view(std::size_t limit = prepared_model_prep_cache_max_bytes)
    {
        const auto n = u32();
        if (!ok || n > limit || n > in.size() - pos) {
            ok = false;
            return {};
        }
        const auto view = in.subspan(pos, n);
        pos += n;
        return view;
    }

    std::vector<std::uint32_t> u32_vec()
    {
        const auto n = count();
        if (!ok || static_cast<std::size_t>(n) * sizeof(std::uint32_t) > in.size() - pos) {
            ok = false;
            return {};
        }
        std::vector<std::uint32_t> v(n);
        if (n > 0)
            read_raw(v.data(), static_cast<std::size_t>(n) * sizeof(std::uint32_t));
        return v;
    }

    std::vector<float> f32_vec()
    {
        const auto n = count();
        if (!ok || static_cast<std::size_t>(n) * sizeof(float) > in.size() - pos) {
            ok = false;
            return {};
        }
        std::vector<float> v(n);
        if (n > 0)
            read_raw(v.data(), static_cast<std::size_t>(n) * sizeof(float));
        return v;
    }

    std::optional<std::uint32_t> opt_u32()
    {
        if (!boolean())
            return std::nullopt;
        return u32();
    }

    std::optional<float> opt_f32()
    {
        if (!boolean())
            return std::nullopt;
        return f32();
    }

    core::Diagnostic diagnostic(int depth = 0)
    {
        core::Diagnostic d;
        d.code = str();
        d.message = str();
        const auto sev = u8();
        if (sev > static_cast<std::uint8_t>(core::ErrorSeverity::Fatal)) {
            ok = false;
            return d;
        }
        d.severity = static_cast<core::ErrorSeverity>(sev);
        d.source_path = str();
        d.json_pointer = str();
        const auto cause_count = count(64);
        if (depth >= 16 && cause_count > 0) {
            ok = false;
            return d;
        }
        d.causes.reserve(cause_count);
        for (std::uint32_t i = 0; i < cause_count && ok; ++i)
            d.causes.push_back(diagnostic(depth + 1));
        return d;
    }
};

std::optional<authoring::ModelPreparation>
try_load_prepared_model_cache(const std::filesystem::path& cache_dir, const std::string& key)
{
    namespace fs = std::filesystem;
    try {
        const auto entry_path = cache_dir / ("prep-" + key + ".bin");
        const auto st = fs::symlink_status(entry_path);
        if (fs::is_symlink(st) || !fs::is_regular_file(st))
            return std::nullopt;
        const auto file_size = fs::file_size(entry_path);
        if (file_size < prepared_model_prep_cache_magic.size() ||
            file_size > prepared_model_prep_cache_max_bytes)
            return std::nullopt;
        std::ifstream input(entry_path, std::ios::binary);
        if (!input)
            return std::nullopt;
        std::vector<std::byte> raw(static_cast<std::size_t>(file_size));
        if (!input.read(reinterpret_cast<char*>(raw.data()),
                        static_cast<std::streamsize>(raw.size())) ||
            input.peek() != std::char_traits<char>::eof() || input.bad())
            return std::nullopt;

        PrepCacheReader r{raw};
        std::array<char, 8> magic{};
        if (!r.read_raw(magic.data(), magic.size()) || magic != prepared_model_prep_cache_magic)
            return std::nullopt;
        if (r.str(256) != key || !r.ok)
            return std::nullopt;

        const auto encoded_model = r.bytes_view();
        if (!r.ok || !core::prepared_model_has_current_layout(encoded_model))
            return std::nullopt;
        auto decoded_model = core::decode_prepared_model(encoded_model);
        if (!decoded_model)
            return std::nullopt;

        authoring::ModelPreparation prepared;
        prepared.model = std::move(decoded_model).value();
        prepared.source_hash = r.str(256);

        // ModelBindingSource
        auto& bs = prepared.binding_source;
        bs.source_revision = r.str(256);
        const auto scene_count = r.count(core::model_limits::asset_scenes);
        bs.scenes.reserve(scene_count);
        for (std::uint32_t i = 0; i < scene_count && r.ok; ++i) {
            core::ModelNamedScene scene;
            scene.name = r.str();
            scene.roots = r.u32_vec();
            scene.clips = r.u32_vec();
            scene.materials = r.u32_vec();
            bs.scenes.push_back(std::move(scene));
        }
        const auto bs_node_count = r.count(core::model_limits::asset_nodes);
        bs.nodes.reserve(bs_node_count);
        for (std::uint32_t i = 0; i < bs_node_count && r.ok; ++i) {
            core::ModelNamedNode node;
            node.name = r.str();
            node.children = r.u32_vec();
            node.mesh = r.opt_u32();
            bs.nodes.push_back(std::move(node));
        }
        const auto bs_clip_count = r.count(core::model_limits::clips);
        bs.clips.reserve(bs_clip_count);
        for (std::uint32_t i = 0; i < bs_clip_count && r.ok; ++i)
            bs.clips.push_back(r.str());
        const auto bs_mat_count = r.count(65536);
        bs.materials.reserve(bs_mat_count);
        for (std::uint32_t i = 0; i < bs_mat_count && r.ok; ++i)
            bs.materials.push_back(r.str());
        const auto bs_morph_mesh_count = r.count(65536);
        bs.morph_targets.reserve(bs_morph_mesh_count);
        for (std::uint32_t i = 0; i < bs_morph_mesh_count && r.ok; ++i) {
            const auto target_count = r.count(core::model_limits::morph_targets);
            std::vector<std::string> targets;
            targets.reserve(target_count);
            for (std::uint32_t j = 0; j < target_count && r.ok; ++j)
                targets.push_back(r.str());
            bs.morph_targets.push_back(std::move(targets));
        }

        // ModelNodeMetadata
        const auto node_meta_count = r.count(core::model_limits::asset_nodes);
        prepared.nodes.reserve(node_meta_count);
        for (std::uint32_t i = 0; i < node_meta_count && r.ok; ++i) {
            authoring::ModelNodeMetadata meta;
            meta.camera = r.opt_u32();
            if (r.boolean()) {
                core::PreparedModelBounds b;
                for (float& v : b.min)
                    v = r.f32();
                for (float& v : b.max)
                    v = r.f32();
                meta.local_bounds = b;
            }
            meta.decomposable = r.boolean();
            if (r.boolean()) {
                core::Transform t;
                t.position = {r.f32(), r.f32(), r.f32()};
                t.rotation = {r.f32(), r.f32(), r.f32(), r.f32()};
                t.scale = {r.f32(), r.f32(), r.f32()};
                t.pivot = {r.f32(), r.f32(), r.f32()};
                const auto bb = r.u8();
                if (bb > static_cast<std::uint8_t>(core::Billboard::Full)) {
                    r.ok = false;
                    break;
                }
                t.billboard = static_cast<core::Billboard>(bb);
                meta.rest_transform = t;
            }
            prepared.nodes.push_back(std::move(meta));
        }

        // ModelClipMetadata
        const auto clip_count = r.count(core::model_limits::clips);
        prepared.clips.reserve(clip_count);
        for (std::uint32_t i = 0; i < clip_count && r.ok; ++i) {
            authoring::ModelClipMetadata clip;
            clip.name = r.str();
            clip.duration = r.f32();
            const auto ch_count = r.count();
            clip.channels.reserve(ch_count);
            for (std::uint32_t j = 0; j < ch_count && r.ok; ++j) {
                authoring::ModelClipChannel ch;
                ch.node = r.u32();
                const auto path_v = r.u8();
                const auto interp_v = r.u8();
                if (path_v > static_cast<std::uint8_t>(authoring::ModelChannelPath::Scale) ||
                    interp_v >
                        static_cast<std::uint8_t>(authoring::ModelInterpolation::CubicSpline)) {
                    r.ok = false;
                    break;
                }
                ch.path = static_cast<authoring::ModelChannelPath>(path_v);
                ch.interpolation = static_cast<authoring::ModelInterpolation>(interp_v);
                ch.times = r.f32_vec();
                ch.values = r.f32_vec();
                clip.channels.push_back(std::move(ch));
            }
            const auto sr_count = r.count(core::model_limits::asset_scenes);
            clip.scene_roots.reserve(sr_count);
            for (std::uint32_t j = 0; j < sr_count && r.ok; ++j)
                clip.scene_roots.push_back(r.u32_vec());
            const auto mt_count = r.count();
            clip.morph_tracks.reserve(mt_count);
            for (std::uint32_t j = 0; j < mt_count && r.ok; ++j) {
                core::ModelMorphTrack track;
                track.node = r.u32();
                track.target = r.u32();
                const auto interp_v = r.u8();
                if (interp_v >
                    static_cast<std::uint8_t>(core::ModelMorphInterpolation::CubicSpline)) {
                    r.ok = false;
                    break;
                }
                track.interpolation = static_cast<core::ModelMorphInterpolation>(interp_v);
                const auto key_count = r.count();
                track.keys.reserve(key_count);
                for (std::uint32_t k = 0; k < key_count && r.ok; ++k) {
                    core::ModelMorphKeyframe kf;
                    kf.time = r.f32();
                    kf.value = r.f32();
                    kf.in_tangent = r.f32();
                    kf.out_tangent = r.f32();
                    track.keys.push_back(kf);
                }
                clip.morph_tracks.push_back(std::move(track));
            }
            prepared.clips.push_back(std::move(clip));
        }

        // ModelCameraMetadata
        const auto cam_count = r.count(65536);
        prepared.cameras.reserve(cam_count);
        for (std::uint32_t i = 0; i < cam_count && r.ok; ++i) {
            authoring::ModelCameraMetadata cam;
            cam.name = r.str();
            cam.perspective = r.boolean();
            cam.yfov = r.f32();
            cam.aspect_ratio = r.opt_f32();
            cam.xmag = r.f32();
            cam.ymag = r.f32();
            cam.znear = r.f32();
            cam.zfar = r.opt_f32();
            prepared.cameras.push_back(std::move(cam));
        }

        // Diagnostics
        const auto diag_count = r.count(4096);
        prepared.diagnostics.reserve(diag_count);
        for (std::uint32_t i = 0; i < diag_count && r.ok; ++i)
            prepared.diagnostics.push_back(r.diagnostic());

        if (!r.ok || r.pos != raw.size())
            return std::nullopt;
        return prepared;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

void write_prepared_model_cache(const std::filesystem::path& cache_dir, const std::string& key,
                                const authoring::ModelPreparation& prepared)
{
    namespace fs = std::filesystem;
    try {
        const auto target_path = cache_dir / ("prep-" + key + ".bin");
        if (fs::exists(target_path))
            return;
        const auto encoded_model = core::encode_prepared_model(prepared.model);
        if (!encoded_model)
            return;

        PrepCacheWriter w;
        w.out.reserve(encoded_model.value().size() + 64 * 1024);
        w.write_raw(prepared_model_prep_cache_magic.data(), prepared_model_prep_cache_magic.size());
        w.str(key);
        w.bytes(encoded_model.value());
        w.str(prepared.source_hash);

        // ModelBindingSource
        const auto& bs = prepared.binding_source;
        w.str(bs.source_revision);
        w.u32(static_cast<std::uint32_t>(bs.scenes.size()));
        for (const auto& scene : bs.scenes) {
            w.str(scene.name);
            w.u32_vec(scene.roots);
            w.u32_vec(scene.clips);
            w.u32_vec(scene.materials);
        }
        w.u32(static_cast<std::uint32_t>(bs.nodes.size()));
        for (const auto& node : bs.nodes) {
            w.str(node.name);
            w.u32_vec(node.children);
            w.opt_u32(node.mesh);
        }
        w.u32(static_cast<std::uint32_t>(bs.clips.size()));
        for (const auto& name : bs.clips)
            w.str(name);
        w.u32(static_cast<std::uint32_t>(bs.materials.size()));
        for (const auto& name : bs.materials)
            w.str(name);
        w.u32(static_cast<std::uint32_t>(bs.morph_targets.size()));
        for (const auto& targets : bs.morph_targets) {
            w.u32(static_cast<std::uint32_t>(targets.size()));
            for (const auto& name : targets)
                w.str(name);
        }

        // ModelNodeMetadata
        w.u32(static_cast<std::uint32_t>(prepared.nodes.size()));
        for (const auto& meta : prepared.nodes) {
            w.opt_u32(meta.camera);
            w.boolean(meta.local_bounds.has_value());
            if (meta.local_bounds) {
                for (float v : meta.local_bounds->min)
                    w.f32(v);
                for (float v : meta.local_bounds->max)
                    w.f32(v);
            }
            w.boolean(meta.decomposable);
            w.boolean(meta.rest_transform.has_value());
            if (meta.rest_transform) {
                const auto& t = *meta.rest_transform;
                w.f32(t.position.x);
                w.f32(t.position.y);
                w.f32(t.position.z);
                w.f32(t.rotation.x);
                w.f32(t.rotation.y);
                w.f32(t.rotation.z);
                w.f32(t.rotation.w);
                w.f32(t.scale.x);
                w.f32(t.scale.y);
                w.f32(t.scale.z);
                w.f32(t.pivot.x);
                w.f32(t.pivot.y);
                w.f32(t.pivot.z);
                w.u8(static_cast<std::uint8_t>(t.billboard));
            }
        }

        // ModelClipMetadata
        w.u32(static_cast<std::uint32_t>(prepared.clips.size()));
        for (const auto& clip : prepared.clips) {
            w.str(clip.name);
            w.f32(clip.duration);
            w.u32(static_cast<std::uint32_t>(clip.channels.size()));
            for (const auto& ch : clip.channels) {
                w.u32(ch.node);
                w.u8(static_cast<std::uint8_t>(ch.path));
                w.u8(static_cast<std::uint8_t>(ch.interpolation));
                w.f32_vec(ch.times);
                w.f32_vec(ch.values);
            }
            w.u32(static_cast<std::uint32_t>(clip.scene_roots.size()));
            for (const auto& roots : clip.scene_roots)
                w.u32_vec(roots);
            w.u32(static_cast<std::uint32_t>(clip.morph_tracks.size()));
            for (const auto& track : clip.morph_tracks) {
                w.u32(track.node);
                w.u32(track.target);
                w.u8(static_cast<std::uint8_t>(track.interpolation));
                w.u32(static_cast<std::uint32_t>(track.keys.size()));
                for (const auto& kf : track.keys) {
                    w.f32(kf.time);
                    w.f32(kf.value);
                    w.f32(kf.in_tangent);
                    w.f32(kf.out_tangent);
                }
            }
        }

        // ModelCameraMetadata
        w.u32(static_cast<std::uint32_t>(prepared.cameras.size()));
        for (const auto& cam : prepared.cameras) {
            w.str(cam.name);
            w.boolean(cam.perspective);
            w.f32(cam.yfov);
            w.opt_f32(cam.aspect_ratio);
            w.f32(cam.xmag);
            w.f32(cam.ymag);
            w.f32(cam.znear);
            w.opt_f32(cam.zfar);
        }

        // Diagnostics
        w.u32(static_cast<std::uint32_t>(prepared.diagnostics.size()));
        for (const auto& d : prepared.diagnostics)
            w.diagnostic(d);

        fs::create_directories(cache_dir);
        const auto tmp_path =
            cache_dir /
            (".tmp-prep-" + key.substr(0, 16) + "-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".bin");
        std::ofstream stream(tmp_path, std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char*>(w.out.data()),
                     static_cast<std::streamsize>(w.out.size()));
        stream.close();
        std::error_code ec;
        if (!stream) {
            fs::remove(tmp_path, ec);
            return;
        }
        fs::rename(tmp_path, target_path, ec);
        if (ec)
            fs::remove(tmp_path, ec);
    } catch (const std::exception&) {
        // Best-effort cache write; ignore read-only directories or races.
    }
}
} // namespace

authoring::ModelPreparation
prepare_pinned_model_asset(const Json& data, const std::filesystem::path& root,
                           const Json& revisions, const std::string& owner_path,
                           const std::filesystem::path* cache_dir, bool need_image_bytes)
{
    namespace fs = std::filesystem;
    using namespace core;
    using namespace authoring;
    const auto fail = [&](std::string code, std::string message) -> void {
        throw NativeCompileDiagnostic(owner_path, std::move(code), std::move(message));
    };
    const auto relative = data.at("source").at("path").as<std::string>();
    const auto source_path = fs::path(std::u8string(relative.begin(), relative.end()));
    const auto matches = [&](const std::string& name, std::string_view bytes) {
        return revisions.contains(name) && revisions.at(name).is_string() &&
               source_revision_matches(bytes, revisions.at(name).as<std::string>());
    };
    if (!revisions.contains(relative))
        fail("model.source_revision", "Model source is not pinned: " + relative);
    const auto cache_key = (cache_dir && !cache_dir->empty())
                               ? pinned_model_prep_cache_key(data, revisions)
                               : std::nullopt;
    if (cache_key && !need_image_bytes) {
        std::error_code ec;
        const auto absolute = fs::canonical(root / source_path, ec);
        const auto boundary = fs::canonical(root, ec);
        if (!ec && fs::is_regular_file(absolute, ec) &&
            fs::file_size(absolute, ec) <= model_limits::source_bytes) {
            const auto [end, file] =
                std::mismatch(boundary.begin(), boundary.end(), absolute.begin(), absolute.end());
            if (end == boundary.end() && file != absolute.end()) {
                if (auto cached = try_load_prepared_model_cache(*cache_dir, *cache_key))
                    return std::move(*cached);
            }
        }
    }
    auto prepared = prepare_model_source(root / source_path, root);
    if (!prepared)
        fail(prepared.error().code, prepared.error().message);
    // Compare the bytes actually consumed by preparation with the
    // admitted source authority, not just filesystem timestamps.
    const auto absolute = fs::canonical(root / source_path);
    const auto boundary = fs::canonical(root);
    const auto [end, file] =
        std::mismatch(boundary.begin(), boundary.end(), absolute.begin(), absolute.end());
    if (end != boundary.end() || file == absolute.end() || !fs::is_regular_file(absolute))
        fail("model.source_revision", "Model source escaped its pinned boundary.");
    const auto size = fs::file_size(absolute);
    if (size > model_limits::source_bytes)
        fail("model.source_revision", "Model source exceeds its byte budget.");
    std::ifstream input(absolute, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad() || !matches(relative, bytes) ||
        "sha256:" + sha256_hex(std::as_bytes(std::span(bytes))) != prepared.value().source_hash)
        fail("model.source_revision", "Model source revision changed: " + relative);
    std::set<std::string> dependencies;
    for (const auto& dependency : prepared.value().dependencies) {
        const auto name =
            (source_path.parent_path() / fs::path(std::u8string(dependency.relative_path.begin(),
                                                                dependency.relative_path.end())))
                .generic_u8string();
        const std::string key(name.begin(), name.end());
        dependencies.insert(key);
        const std::string_view consumed(reinterpret_cast<const char*>(dependency.bytes.data()),
                                        dependency.bytes.size());
        if (!matches(key, consumed))
            fail("model.source_revision", "Model dependency revision changed: " + key);
    }
    const auto declared = data.get_value_or<std::vector<std::string>>("modelDependencies",
                                                                      std::vector<std::string>{});
    if (dependencies != std::set<std::string>(declared.begin(), declared.end()))
        fail("model.dependencies_changed", "Model dependency topology changed.");
#if NOVELTEA_ENABLE_OZZ_ANIMATION
    if (!prepared.value().clips.empty()) {
        auto converted = convert_model_clips(prepared.value());
        if (!converted)
            fail(converted.error().code, converted.error().message);
    }
#else
    for (const auto& clip : prepared.value().clips) {
        if (!clip.channels.empty())
            fail("model.evaluator_unavailable", "TRS animation requires the Ozz converter.");
        auto bytes =
            encode_morph_only_model_clip(prepared.value().model.nodes.size(), clip.morph_tracks);
        if (!bytes)
            fail("model.invalid_clip", "Invalid prepared morph clip.");
        prepared.value().model.clips.push_back(std::move(*bytes));
    }
#endif
    if (cache_key)
        write_prepared_model_cache(*cache_dir, *cache_key, prepared.value());
    return std::move(prepared).value();
}

// Stage and Composition nodes already participate in both sc2 projections.
// Hash resolved structure once per Asset, excluding geometry and image bytes.
static std::string model_structure_hash(const authoring::ModelPreparation& prepared,
                                        const Json& bindings)
{
    Json structure =
        Json::object({{"bindings", bindings},
                      {"defaultScene", prepared.model.default_scene.value_or(UINT32_MAX)}});
    if (!prepared.model.scenes.empty())
        structure["scenes"] = Json::array();
    for (const auto& scene : prepared.model.scenes)
        structure["scenes"].push_back(Json::array({scene.name, scene.roots}));
    if (!prepared.model.nodes.empty())
        structure["nodes"] = Json::array();
    for (const auto& node : prepared.model.nodes) {
        Json entry = Json::array({node.name, node.local, node.children});
        if (node.rest_trs) {
            const auto& rest = *node.rest_trs;
            entry.push_back(
                Json::array({rest.position.x, rest.position.y, rest.position.z, rest.rotation.x,
                             rest.rotation.y, rest.rotation.z, rest.rotation.w, rest.scale.x,
                             rest.scale.y, rest.scale.z}));
        }
        if (node.skin || (node.mesh && !prepared.model.meshes[*node.mesh].morph_targets.empty()))
            entry.push_back(Json::object({{"mesh", node.mesh.value_or(UINT32_MAX)},
                                          {"skin", node.skin.value_or(UINT32_MAX)},
                                          {"weights", node.morph_weights}}));
        structure["nodes"].push_back(std::move(entry));
    }
    for (std::uint32_t mesh = 0; mesh < prepared.model.meshes.size(); ++mesh)
        for (const auto& target : prepared.model.meshes[mesh].morph_targets) {
            if (!structure.contains("morphTargets"))
                structure["morphTargets"] = Json::array();
            structure["morphTargets"].push_back(
                Json::array({mesh, target.name, target.default_weight}));
        }
    if (!prepared.model.skins.empty())
        structure["skins"] = Json::array();
    for (const auto& skin : prepared.model.skins) {
        Json joints = Json::array();
        for (const auto& joint : skin.joints)
            joints.push_back(Json::array({joint.node, joint.inverse_bind}));
        structure["skins"].push_back(Json::array({skin.name, std::move(joints)}));
    }
    if (!prepared.clips.empty())
        structure["clips"] = Json::array();
    for (const auto& clip : prepared.clips) {
        Json channels = Json::array();
        for (const auto& channel : clip.channels)
            channels.push_back(
                Json::array({channel.node, channel.path, channel.interpolation,
                             core::sha256_hex(std::as_bytes(std::span(channel.times))),
                             core::sha256_hex(std::as_bytes(std::span(channel.values)))}));
        Json entry = Json::array({clip.name, clip.duration, channels});
        if (!clip.morph_tracks.empty()) {
            Json tracks = Json::array();
            for (const auto& track : clip.morph_tracks) {
                static_assert(sizeof(core::ModelMorphKeyframe) == 4 * sizeof(float));
                tracks.push_back(
                    Json::array({track.node, track.target, track.interpolation,
                                 core::sha256_hex(std::as_bytes(std::span(track.keys)))}));
            }
            entry.push_back(std::move(tracks));
        }
        structure["clips"].push_back(std::move(entry));
    }
    const auto canonical = json_access::dump(structure);
    return core::sha256_hex(std::as_bytes(std::span(canonical)));
}

ModelAttachmentLowerer
pinned_model_attachment_lowerer(const Json& project, const std::filesystem::path& root,
                                const Json& revisions,
                                std::optional<std::pair<std::string, std::uint32_t>> preview_scene,
                                std::optional<std::filesystem::path> cache_dir)
{
    namespace fs = std::filesystem;
    using namespace core;
    using namespace authoring;
    struct PreparedAsset {
        ModelPreparation prepared;
        std::vector<ModelBinding> bindings;
        std::map<ModelTextureKey, Json> images;
        std::string structure_hash;
        std::map<std::uint32_t, Json> materials = {};
    };
    std::vector<std::string> vrma_assets;
    for (const auto& [id, record] : object(project, "assets").object_range()) {
        const auto& data = object(record, "data");
        if (json_access::value_or(data, "kind", std::string{}) != "model")
            continue;
        auto source = string(object(data, "source"), "path");
        std::ranges::transform(source, source.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        if (source.ends_with(".vrma") && revisions.contains(string(object(data, "source"), "path")))
            vrma_assets.push_back(id);
    }
    // Do not make an otherwise unused animation library a package dependency.
    // Static clip references, Controller Model dependencies and explicitly
    // declared Lua resource dependencies are the closed dynamic library set.
    if (!vrma_assets.empty()) {
        std::set<std::string> declared;
        const auto add_reference = [&](const Json& value) {
            const auto id = string(object(value, "$ref"), "id");
            if (!id.empty())
                declared.insert(id);
        };
        const auto visit = [&](const auto& self, const Json& value) -> void {
            if (value.is_array()) {
                for (const auto& child : value.array_range())
                    self(self, child);
            } else if (value.is_object()) {
                if (value.contains("clipAsset"))
                    add_reference(value.at("clipAsset"));
                for (const auto& model :
                     array(object(value, "dependencies"), "models").array_range())
                    add_reference(model);
                for (const auto& target :
                     array(object(value, "additionalDependencies"), "targets").array_range())
                    if (json_access::value_or(target, "kind", std::string{}) == "record" &&
                        json_access::value_or(target, "collection", std::string{}) == "assets")
                        declared.insert(string(target, "id"));
                for (const auto& [key, child] : value.object_range()) {
                    (void)key;
                    self(self, child);
                }
            }
        };
        for (const auto* collection :
             {"stages", "compositions", "scenes", "dialogues", "rooms", "characters", "archetypes",
              "interactables", "interactions", "verbs", "scripts", "layouts", "motion-tracks"})
            visit(visit, object(project, collection));
        std::erase_if(vrma_assets, [&](const auto& id) { return !declared.contains(id); });
    }
    return [&project, root, &revisions, preview_scene, vrma_assets = std::move(vrma_assets),
            cache_dir = std::move(cache_dir), cache = std::map<std::string, PreparedAsset>{},
            animation_cache = std::map<std::string, ModelPreparation>{}](
               const Json& authored, const std::string& path) mutable -> Json {
        const auto fail = [&](std::string code, std::string message) -> void {
            throw NativeCompileDiagnostic(path, std::move(code), std::move(message));
        };
        const auto asset = reference(authored.at("asset"), "asset");
        const auto id = asset.at("id").as<std::string>();
        const auto& assets = object(project, "assets");
        const auto require_image = [&](const Json& ref) {
            const auto image = reference(ref, "asset");
            const auto image_id = image.at("id").as<std::string>();
            if (!assets.contains(image_id) || assets.at(image_id).at("data").at("kind") != "image")
                fail("model.texture_asset_kind", "Model texture must reference an Image Asset.");
            return image;
        };
        if (!assets.contains(id) || assets.at(id).at("data").at("kind") != "model")
            fail("model.asset_kind", "Model must reference a Model Asset.");
        auto found = cache.find(id);
        if (found == cache.end()) {
            const auto& data = assets.at(id).at("data");
            const auto* cache_ptr = cache_dir ? &*cache_dir : nullptr;
            PreparedAsset record{
                prepare_pinned_model_asset(data, root, revisions, path, cache_ptr, false),
                {},
                {},
                {}};
            std::set<std::string> keys;
            for (const auto& raw : array(data, "modelBindings").array_range()) {
                auto binding = decode_authoring_model_binding(raw);
                if (!keys.insert(binding.key).second)
                    fail("model.binding_key", "Duplicate Model Binding key.");
                const auto resolved =
                    resolve_model_binding(record.prepared.binding_source, binding);
                if (!resolved) {
                    const auto diagnostic = model_binding_diagnostic(resolved.error());
                    fail(diagnostic.code, diagnostic.message);
                }
                if (raw.contains("material")) {
                    const auto material = reference(raw.at("material"), "material");
                    if (resolved.value().kind != ModelBindingKind::Material ||
                        !record.materials.emplace(resolved.value().index, material).second)
                        fail("model.material_binding_conflict",
                             "Duplicate Model material binding.");
                }
                for (const auto& [name, image] : object(raw, "textureOverrides").object_range()) {
                    const auto channel = parse_model_texture_channel(name);
                    if (!channel || resolved.value().kind != ModelBindingKind::Material ||
                        (record.prepared.model.materials[resolved.value().index].unlit &&
                         !raw.contains("material") && *channel != ModelTextureChannel::BaseColor))
                        fail("model.texture_channel_invalid",
                             "Incompatible Model texture channel: " + name);
                    if (!record.images
                             .emplace(ModelTextureKey{resolved.value().index, *channel},
                                      require_image(image))
                             .second)
                        fail("model.texture_binding_conflict", "Duplicate Model texture binding.");
                }
                record.bindings.push_back(std::move(binding));
            }
            record.structure_hash =
                model_structure_hash(record.prepared, array(data, "modelBindings"));
            found = cache.emplace(id, std::move(record)).first;
        }
        const auto& record = found->second;
        if (json_access::value_or(authored, "_modelCapabilities", false)) {
            if (!prepared_model_requires_vrm(record.prepared.model))
                return nullptr;
            return Json::object(
                {{"animationOnly", record.prepared.model.animation_only},
                 {"hasBoneTracks", std::ranges::any_of(record.prepared.clips, [](const auto& clip) {
                      return !clip.channels.empty();
                  })}});
        }
        const auto lower_occurrence = [&](const Json& authored,
                                          std::optional<std::uint32_t> forced_scene) -> Json {
            ModelOccurrenceSelectors selectors;
            if (authored.contains("scene"))
                selectors.scene = authored.at("scene").as<std::string>();
            if (authored.contains("sceneOrdinal")) {
                const auto& ordinal = authored.at("sceneOrdinal");
                selectors.scene_ordinal =
                    ModelSceneOrdinal{ordinal.at("index").as<std::uint32_t>(),
                                      ordinal.at("sourceRevision").as<std::string>()};
            }
            if (authored.contains("roots"))
                selectors.roots = authored.at("roots").as<std::vector<std::string>>();
            if (json_access::value_or(authored, "rootTransformMode", std::string("model-owned")) ==
                "stage-owned")
                selectors.root_transform_mode = ModelRootTransformMode::StageOwned;
            selectors.excluded_clips = authored.get_value_or<std::vector<std::string>>(
                "excludedClips", std::vector<std::string>{});
            std::vector<AuthoredModelNodeOverride> overrides;
            const auto vec = [](const Json& value) -> Vec3 {
                return {value[0].as<float>(), value[1].as<float>(), value[2].as<float>()};
            };
            for (const auto& [key, value] : object(authored, "nodeOverrides").object_range()) {
                selectors.node_overrides.push_back(key);
                TransformOverride transform;
                if (value.contains("position"))
                    transform.position = vec(value.at("position"));
                if (value.contains("rotationDeg"))
                    transform.rotation = euler_yxz_degrees(vec(value.at("rotationDeg")));
                if (value.contains("scale"))
                    transform.scale = vec(value.at("scale"));
                overrides.push_back(
                    {key, transform,
                     json_access::value_or(value, "mode", std::string("replace")) == "additive"});
            }
            for (const auto& [key, value] : object(authored, "materialOverrides").object_range()) {
                (void)value;
                selectors.texture_overrides.push_back(key);
            }
            for (const auto& [key, value] : object(authored, "textureOverrides").object_range()) {
                (void)value;
                if (!object(authored, "materialOverrides").contains(key))
                    selectors.texture_overrides.push_back(key);
            }
            if (forced_scene)
                selectors.preview_scene = forced_scene;
            else if (preview_scene && preview_scene->first == id)
                selectors.preview_scene = preview_scene->second;
            const auto resolved =
                resolve_model_occurrence(record.prepared, record.bindings, selectors);
            if (!resolved)
                fail(resolved.error().code, resolved.error().message);
            const auto lowered = lower_static_model_occurrence(record.prepared, record.bindings,
                                                               selectors, overrides);
            if (!lowered)
                fail(lowered.error().code, lowered.error().message);
            const auto& occurrence = lowered.value();
            Json result = Json::object({{"asset", asset},
                                        {"scene", occurrence.scene},
                                        {"ozzClipCount", record.prepared.clips.size()},
                                        {"activeNodeCount", resolved.value().subtrees.nodes.size()},
                                        {"structureHash", record.structure_hash}});
            if (occurrence.roots)
                result["roots"] = *occurrence.roots;
            if (occurrence.stage_owned_root)
                result["rootTransformMode"] = "stage-owned";
            if (!resolved.value().excluded_clips.empty())
                result["excludedClips"] = resolved.value().excluded_clips;
            for (const auto& entry : occurrence.local_overrides) {
                if (!result.contains("nodeOverrides"))
                    result["nodeOverrides"] = Json::array();
                Json wire = Json::object({{"node", entry.node}});
                const auto& transform = entry.transform;
                if (transform.position)
                    wire["position"] = Json::array(
                        {transform.position->x, transform.position->y, transform.position->z});
                if (transform.rotation)
                    wire["rotation"] = Json::array({transform.rotation->x, transform.rotation->y,
                                                    transform.rotation->z, transform.rotation->w});
                if (transform.scale)
                    wire["scale"] =
                        Json::array({transform.scale->x, transform.scale->y, transform.scale->z});
                if (entry.additive)
                    wire["additive"] = true;
                result["nodeOverrides"].push_back(std::move(wire));
            }
            std::map<ModelTextureKey, Json> images;
            std::set<std::uint32_t> selected_materials;
            for (const auto node : resolved.value().subtrees.nodes)
                if (const auto mesh = record.prepared.model.nodes[node].mesh)
                    for (const auto& primitive : record.prepared.model.meshes[*mesh].primitives)
                        if (primitive.material)
                            selected_materials.insert(*primitive.material);
            for (const auto& [key, image] : record.images)
                if (selected_materials.contains(key.material))
                    images.emplace(key, image);
            std::map<std::uint32_t, Json> slots;
            for (const auto& [slot, material] : record.materials)
                if (selected_materials.contains(slot))
                    slots[slot] = Json::object(
                        {{"slot", slot},
                         {"materialApplication", Json::object({{"material", material},
                                                               {"parameters", Json::array()},
                                                               {"textures", Json::array()}})}});
            for (std::size_t i = 0; i < selectors.texture_overrides.size(); ++i) {
                const auto slot = resolved.value().texture_overrides[i];
                const auto& key = selectors.texture_overrides[i];
                const auto source = object(object(authored, "materialOverrides"), key);
                Json entry =
                    slots.contains(slot) ? slots.at(slot) : Json(Json::object({{"slot", slot}}));
                const auto effective_material =
                    source.contains("material")       ? reference(source.at("material"), "material")
                    : record.materials.contains(slot) ? record.materials.at(slot)
                                                      : Json(nullptr);
                if (!effective_material.is_null()) {
                    auto overrides = material_overrides(source);
                    // Standard Engine3D samplers use the same typed texture requests as
                    // glTF channels. Occurrence channel shorthand is applied afterward.
                    auto named_textures = array(overrides, "materialTextures");
                    Json custom_textures = Json::array();
                    for (const auto& texture : named_textures.array_range()) {
                        const auto name = texture.at("name").as<std::string>();
                        const auto channel =
                            name.starts_with("s_")
                                ? parse_model_texture_channel(std::string_view(name).substr(2))
                                : std::nullopt;
                        if (channel && texture.contains("source"))
                            images.insert_or_assign(ModelTextureKey{slot, *channel},
                                                    texture.at("source"));
                        else
                            custom_textures.push_back(texture);
                    }
                    overrides["materialTextures"] = std::move(custom_textures);
                    entry["materialApplication"] =
                        Json::object({{"material", effective_material},
                                      {"parameters", array(overrides, "materialParameters")},
                                      {"textures", array(overrides, "materialTextures")}});
                } else if (!object(source, "parameters").empty() ||
                           !object(source, "textures").empty()) {
                    fail("model.material_application_missing",
                         "Model Material parameters and named samplers require a Material.");
                }
                for (const auto* field : {"alphaMode", "alphaCutoff", "doubleSided"})
                    if (source.contains(field))
                        entry[field] = source.at(field);
                if (entry.size() > 1)
                    slots.insert_or_assign(slot, std::move(entry));
                auto channels = object(source, "textureOverrides");
                channels.merge_or_update(object(object(authored, "textureOverrides"), key));
                for (const auto& [name, image] : channels.object_range()) {
                    const auto channel = parse_model_texture_channel(name);
                    if (!channel || (record.prepared.model.materials[slot].unlit &&
                                     *channel != ModelTextureChannel::BaseColor &&
                                     (!slots.contains(slot) ||
                                      !slots.at(slot).contains("materialApplication"))))
                        fail("model.texture_channel_invalid",
                             "Incompatible Model texture channel: " + name);
                    images.insert_or_assign(ModelTextureKey{slot, *channel}, require_image(image));
                }
            }
            if (slots.size() > model_limits::texture_slots)
                fail("model.budget_exceeded", "Model material override budget exceeded.");
            // Check the effective pipeline after sparse alpha overrides, not the original glTF
            // modes.
            if (json_access::value_or(authored, "castShadows", false) &&
                !selected_materials.empty() &&
                std::ranges::all_of(selected_materials, [&](const std::uint32_t slot) {
                    const auto entry = slots.find(slot);
                    if (entry != slots.end()) {
                        if (entry->second.contains("alphaMode"))
                            return entry->second.at("alphaMode") == "blend";
                        if (entry->second.contains("materialApplication")) {
                            const auto pipeline = authored_material_pipeline(
                                project, entry->second.at("materialApplication")
                                             .at("material")
                                             .at("id")
                                             .as<std::string>());
                            if (pipeline.alpha_mode)
                                return *pipeline.alpha_mode == "blend";
                        }
                    }
                    return record.prepared.model.materials[slot].alpha_mode ==
                           ModelAlphaMode::Blend;
                }))
                fail("spatial.blend_model_shadow_ignored",
                     "Explicit castShadows requires at least one non-blend Model surface.");
            for (auto& [slot, entry] : slots) {
                (void)slot;
                if (!result.contains("materialOverrides"))
                    result["materialOverrides"] = Json::array();
                result["materialOverrides"].push_back(std::move(entry));
            }
            if (images.size() > model_limits::texture_slots)
                fail("model.budget_exceeded", "Model texture override budget exceeded.");
            for (const auto& [slot, image] : images) {
                if (!result.contains("textures"))
                    result["textures"] = Json::array();
                result["textures"].push_back(
                    Json::object({{"slot", slot.material},
                                  {"channel", model_texture_channel_name(slot.channel)},
                                  {"image", image}}));
            }
            const auto node_count = static_cast<std::uint32_t>(record.prepared.model.nodes.size());
            if (node_count > 0) {
                ModelPlaybackCatalog catalog;
                catalog.writable.assign(node_count, false);
                for (const auto excluded_clip : resolved.value().excluded_clips)
                    catalog.excluded.insert(excluded_clip);
                std::vector<std::uint32_t> writable_nodes;
                std::set<std::uint32_t> subtree_nodes(resolved.value().subtrees.nodes.begin(),
                                                      resolved.value().subtrees.nodes.end());
                for (const auto node : subtree_nodes) {
                    if (occurrence.stage_owned_root &&
                        node == resolved.value().subtrees.roots.front())
                        continue;
                    if (decompose_model_rest_matrix(record.prepared.model.nodes[node].local)) {
                        catalog.writable[node] = true;
                        writable_nodes.push_back(node);
                    }
                }
                Json catalog_clips = Json::array();
                for (const auto& clip : record.prepared.clips) {
                    ModelClipDefinition def{clip.duration, {}};
                    Json channels = Json::array();
                    for (const auto& channel : clip.channels) {
                        const auto prop = channel.path == ModelChannelPath::Translation
                                              ? ModelProperty::Translation
                                          : channel.path == ModelChannelPath::Rotation
                                              ? ModelProperty::Rotation
                                              : ModelProperty::Scale;
                        def.channels.insert({channel.node, prop});
                    }
                    for (const auto ch : def.channels) {
                        const char* prop_name =
                            ch.property == ModelProperty::Translation ? "translation"
                            : ch.property == ModelProperty::Rotation  ? "rotation"
                                                                      : "scale";
                        channels.push_back(
                            Json::object({{"node", ch.node}, {"property", prop_name}}));
                    }
                    Json morph_channels = Json::array();
                    for (const auto& track : clip.morph_tracks) {
                        def.morph_channels.insert({track.node, track.target});
                        morph_channels.push_back(
                            Json::object({{"node", track.node}, {"target", track.target}}));
                    }
                    Json wire_clip =
                        Json::object({{"duration", clip.duration}, {"channels", channels}});
                    if (!morph_channels.empty())
                        wire_clip["morphChannels"] = std::move(morph_channels);
                    catalog_clips.push_back(std::move(wire_clip));
                    catalog.clips.push_back(std::move(def));
                }
                result["playbackCatalog"] = Json::object({{"nodeCount", node_count},
                                                          {"writableNodes", writable_nodes},
                                                          {"clips", std::move(catalog_clips)}});
                Json parents = Json::array();
                for (std::uint32_t i = 0; i < node_count; ++i)
                    parents.push_back(nullptr);
                for (const auto node : subtree_nodes)
                    for (const auto child : record.prepared.model.nodes[node].children)
                        if (subtree_nodes.contains(child))
                            parents[child] = node;
                result["playbackCatalog"]["nodeParents"] = std::move(parents);
                if (record.prepared.model.vrm) {
                    catalog.vrm_expression_keys.emplace();
                    for (const auto& [name, _] : record.prepared.model.vrm->expressions)
                        catalog.vrm_expression_keys->insert(name);
                    result["playbackCatalog"]["vrmExpressionKeys"] = *catalog.vrm_expression_keys;
                }
                catalog.blocked_tracking_nodes = model_spring_tracking_nodes(record.prepared.model);
                if (!catalog.blocked_tracking_nodes.empty())
                    result["playbackCatalog"]["blockedTrackingNodes"] =
                        catalog.blocked_tracking_nodes;
                const auto& binding_source = record.prepared.binding_source;
                const auto& scene = binding_source.scenes[occurrence.scene];
                std::set<std::string> binding_keys;
                for (const auto& binding : record.bindings)
                    binding_keys.insert(binding.key);
                std::map<std::string, std::size_t> clip_name_counts;
                for (const auto index : scene.clips)
                    if (!binding_source.clips[index].empty())
                        ++clip_name_counts[binding_source.clips[index]];
                Json clip_keys = Json::object();
                for (const auto i : scene.clips) {
                    const auto& name = binding_source.clips[i];
                    if (!name.empty() && !binding_keys.contains(name) &&
                        clip_name_counts[name] == 1)
                        clip_keys[name] = i;
                }
                std::map<std::string, std::size_t> node_name_counts;
                std::set<std::uint32_t> scene_nodes;
                auto pending = scene.roots;
                while (!pending.empty()) {
                    const auto node = pending.back();
                    pending.pop_back();
                    if (!scene_nodes.insert(node).second)
                        continue;
                    const auto& entry = binding_source.nodes[node];
                    pending.insert(pending.end(), entry.children.begin(), entry.children.end());
                    const auto& name = entry.name;
                    if (!name.empty())
                        ++node_name_counts[name];
                }
                Json node_keys = Json::object();
                for (const auto node : subtree_nodes) {
                    const auto& name = record.prepared.model.nodes[node].name;
                    if (!name.empty() && !binding_keys.contains(name) &&
                        node_name_counts[name] == 1)
                        node_keys[name] = node;
                }
                for (const auto& binding : record.bindings) {
                    if (std::holds_alternative<ModelMorphSelector>(binding.selector))
                        continue;
                    const auto kind = std::holds_alternative<ModelNodeSelector>(binding.selector)
                                          ? ModelBindingKind::Node
                                      : std::holds_alternative<ModelClipSelector>(binding.selector)
                                          ? ModelBindingKind::Clip
                                          : ModelBindingKind::Material;
                    const auto target = resolve_model_name(binding_source, record.bindings, kind,
                                                           occurrence.scene, binding.key);
                    if (!target)
                        continue;
                    if (target.value().kind == ModelBindingKind::Clip)
                        clip_keys[binding.key] = target.value().index;
                    else if (target.value().kind == ModelBindingKind::Node &&
                             subtree_nodes.contains(target.value().index))
                        node_keys[binding.key] = target.value().index;
                }
                if (!clip_keys.empty())
                    result["clipKeys"] = std::move(clip_keys);
                if (!node_keys.empty())
                    result["nodeKeys"] = node_keys;
                if (record.prepared.model.vrm)
                    for (const auto& [bone, binding] : record.prepared.model.vrm->humanoid.bones)
                        if (subtree_nodes.contains(binding.node))
                            result["humanoidBoneKeys"][bone] = binding.node;
                std::set<std::string> morph_names;
                for (const auto node : subtree_nodes) {
                    const auto mesh = record.prepared.model.nodes[node].mesh;
                    if (!mesh)
                        continue;
                    const auto& targets = binding_source.morph_targets[*mesh];
                    for (std::uint32_t target = 0; target < targets.size(); ++target) {
                        catalog.morph_channels.insert({node, target});
                        if (!targets[target].empty() && !binding_keys.contains(targets[target]))
                            morph_names.insert(targets[target]);
                    }
                }
                for (const auto& binding : record.bindings)
                    if (std::holds_alternative<ModelMorphSelector>(binding.selector))
                        morph_names.insert(binding.key);
                Json morph_keys = Json::object();
                for (const auto& name : morph_names) {
                    const auto targets = resolve_model_morph_name(
                        binding_source, record.bindings, resolved.value().subtrees.nodes, name);
                    if (!targets)
                        continue;
                    Json channels = Json::array();
                    for (const auto channel : targets.value().morph_targets) {
                        catalog.morph_keys[name].insert(channel);
                        channels.push_back(
                            Json::object({{"node", channel.node}, {"target", channel.target}}));
                    }
                    morph_keys[name] = std::move(channels);
                }
                if (!catalog.morph_channels.empty()) {
                    Json channels = Json::array();
                    for (const auto channel : catalog.morph_channels)
                        channels.push_back(
                            Json::object({{"node", channel.node}, {"target", channel.target}}));
                    result["playbackCatalog"]["morphChannels"] = std::move(channels);
                }
                if (!morph_keys.empty())
                    result["playbackCatalog"]["morphKeys"] = std::move(morph_keys);
                const auto resolve_writable_node = [&](const std::string& name) -> std::uint32_t {
                    const auto* found = json_access::member(node_keys, name);
                    if (!found)
                        fail("model.node_unavailable",
                             "Unknown or ambiguous Model Node '" + name + "'.");
                    const auto index = found->as<std::uint32_t>();
                    if (index >= catalog.writable.size() || !catalog.writable[index])
                        fail("model.locked_node", "Model Node '" + name + "' is not writable.");
                    return index;
                };
                std::map<std::uint32_t, bool> visibility;
                for (const auto& [name, visible] :
                     object(authored, "nodeVisibility").object_range())
                    if (!visibility.emplace(resolve_writable_node(name), visible.as<bool>()).second)
                        fail("model.node_visibility_conflict",
                             "Duplicate resolved Model visibility node.");
                for (const auto& [index, visible] : visibility) {
                    if (!result.contains("nodeVisibility"))
                        result["nodeVisibility"] = Json::array();
                    result["nodeVisibility"].push_back(
                        Json::object({{"node", index}, {"visible", visible}}));
                }
                // The prepared morph binding catalogue is supplied by #809.
                // Validate against it rather than silently dropping authored weights.
                ModelPlayback morph_probe;
                for (const auto& [key, weight] : object(authored, "morphWeights").object_range()) {
                    const auto value = weight.as<double>();
                    if (!morph_probe.set_morph_weight(catalog, key, value))
                        fail("model.morph_unavailable",
                             "Unknown or invalid Model morph override '" + key + "'.");
                    result["morphWeights"][key] = value;
                }
                // Humanoid intent is backend-neutral. Resolve explicit Model
                // Node selectors here; the compiled decoder checks bounds,
                // uniqueness and ancestry before the occurrence is admitted.
                ModelPlayback expression_probe;
                for (const auto& [key, weight] :
                     object(authored, "expressionWeights").object_range()) {
                    const auto value = weight.as<double>();
                    if (!record.prepared.model.vrm ||
                        !record.prepared.model.vrm->expressions.contains(key) ||
                        !expression_probe.set_expression_weight(key, value))
                        fail("model.invalid_expression",
                             "Unknown or invalid Model expression '" + key + "'.");
                    result["expressionWeights"][key] = value;
                }
                if (authored.contains("gaze"))
                    result["gaze"] = authored.at("gaze");
                if (authored.contains("gazeBinding")) {
                    auto binding = authored.at("gazeBinding");
                    for (auto& entry : binding.object_range())
                        entry.value() = resolve_writable_node(entry.value().as<std::string>());
                    result["gazeBinding"] = std::move(binding);
                }
                for (auto chain : array(authored, "ik").array_range()) {
                    auto& binding = chain.at("binding");
                    if (!binding.contains("limb"))
                        for (const auto* field : {"start", "mid", "end"})
                            binding[field] =
                                resolve_writable_node(binding.at(field).as<std::string>());
                    if (!result.contains("ik"))
                        result["ik"] = Json::array();
                    result["ik"].push_back(std::move(chain));
                }
                const auto register_library = [&](const std::string& external_id, bool required) {
                    const auto asset_id = AssetId::create(external_id);
                    if (!asset_id || !assets.contains(external_id) ||
                        assets.at(external_id).at("data").at("kind") != "model") {
                        if (required)
                            fail("model.clip_unavailable", "Unknown VRMA Model Asset.");
                        return;
                    }
                    if (catalog.external_clips.contains(asset_id.value()))
                        return;
                    auto found = animation_cache.find(external_id);
                    if (found == animation_cache.end())
                        found = animation_cache
                                    .emplace(external_id,
                                             prepare_pinned_model_asset(
                                                 assets.at(external_id).at("data"), root, revisions,
                                                 path, cache_dir ? &*cache_dir : nullptr, false))
                                    .first;
                    const auto& library = found->second.model;
                    auto definitions = model_vrma_clip_catalog(library, record.prepared.model);
                    if (!definitions) {
                        if (required)
                            fail(definitions.error().code, definitions.error().message);
                        return;
                    }
                    Json wire = Json::array();
                    for (const auto& definition : definitions.value()) {
                        Json channels = Json::array();
                        for (const auto channel : definition.channels)
                            channels.push_back(Json::object(
                                {{"node", channel.node},
                                 {"property", channel.property == ModelProperty::Rotation
                                                  ? "rotation"
                                                  : "translation"}}));
                        Json item = Json::object(
                            {{"duration", definition.duration}, {"channels", std::move(channels)}});
                        if (!definition.expression_channels.empty())
                            item["expressionChannels"] = definition.expression_channels;
                        if (definition.look_at)
                            item["lookAt"] = true;
                        wire.push_back(std::move(item));
                    }
                    std::map<std::string, std::size_t> name_counts;
                    for (const auto& clip : library.vrma->clips)
                        ++name_counts[clip.name];
                    std::map<std::string, std::uint32_t> keys;
                    for (std::uint32_t i = 0; i < library.vrma->clips.size(); ++i) {
                        const auto& name = library.vrma->clips[i].name;
                        if (!name.empty() && name_counts[name] == 1)
                            keys.emplace(name, i);
                    }
                    result["playbackCatalog"]["externalClips"][external_id] = std::move(wire);
                    if (!keys.empty())
                        result["playbackCatalog"]["externalClipKeys"][external_id] = keys;
                    catalog.external_clip_keys.emplace(asset_id.value(), std::move(keys));
                    catalog.external_clips.emplace(asset_id.value(),
                                                   std::move(definitions).value());
                };
                // Dynamic commands can choose any declared VRMA library. Prepare
                // each library once per compiler pass and certify its mapping
                // against this target; incompatible targets get no catalog.
                if (record.prepared.model.vrm)
                    for (const auto& external_id : vrma_assets) {
                        register_library(external_id, false);
                        const auto id = AssetId::create(external_id);
                        if (id && catalog.external_clips.contains(id.value()))
                            catalog.external_clip_dependencies.insert(id.value());
                    }
                if (!catalog.external_clip_dependencies.empty()) {
                    Json dependencies = Json::array();
                    for (const auto& dependency : catalog.external_clip_dependencies)
                        dependencies.push_back(dependency.text());
                    result["playbackCatalog"]["externalClipDependencies"] = std::move(dependencies);
                }
                if (authored.contains("clips")) {
                    ModelPlayback probe;
                    Json lowered_clips = Json::array();
                    for (const auto& raw_clip : array(authored, "clips").array_range()) {
                        const auto selector = raw_clip.at("clip").as<std::string>();
                        ModelClipRequest req{0};
                        if (raw_clip.contains("clipAsset")) {
                            const auto ref = reference(raw_clip.at("clipAsset"), "asset");
                            const auto external_id = ref.at("id").as<std::string>();
                            register_library(external_id, true);
                            req.clip_asset = AssetId::create(external_id).value();
                            const auto& keys = catalog.external_clip_keys.at(*req.clip_asset);
                            const auto index = keys.find(selector);
                            if (index == keys.end())
                                fail("model.clip_unavailable",
                                     "Unknown or ambiguous VRMA clip: " + selector);
                            req.clip = index->second;
                        } else {
                            const auto resolved_clip = resolve_model_name(
                                record.prepared.binding_source, record.bindings,
                                ModelBindingKind::Clip, occurrence.scene, selector);
                            if (!resolved_clip) {
                                const auto diag = model_binding_diagnostic(resolved_clip.error());
                                fail(diag.code, diag.message);
                            }
                            req.clip = resolved_clip.value().index;
                        }
                        const auto loop_str =
                            json_access::value_or(raw_clip, "loopMode", std::string("once"));
                        req.loop = loop_str == "loop"        ? MotionTrackLoop::Loop
                                   : loop_str == "ping-pong" ? MotionTrackLoop::PingPong
                                                             : MotionTrackLoop::Once;
                        const auto clock_str =
                            json_access::value_or(raw_clip, "clock", std::string("gameplay"));
                        req.clock =
                            clock_str == "ambient" ? ModelClock::Ambient : ModelClock::Gameplay;
                        req.rate = json_access::value_or(raw_clip, "rate", 1.0);
                        req.paused = json_access::value_or(raw_clip, "paused", false);
                        const auto layer = json_access::value_or(raw_clip, "layer", 0u);
                        if (layer >= model_layer_count)
                            fail("model.invalid_layer", "Model layer must be in [0, 7].");
                        req.layer = static_cast<std::uint8_t>(layer);
                        if (raw_clip.contains("mode") || raw_clip.contains("weight") ||
                            raw_clip.contains("mask")) {
                            ModelLayerSettings settings;
                            const auto mode =
                                json_access::value_or(raw_clip, "mode", std::string("override"));
                            if (mode != "override" && mode != "additive")
                                fail("model.invalid_layer", "Invalid Model layer mode.");
                            settings.mode = mode == "additive" ? ModelLayerMode::Additive
                                                               : ModelLayerMode::Override;
                            settings.weight = json_access::value_or(raw_clip, "weight", 1.0);
                            for (const auto& name : array(raw_clip, "mask").array_range())
                                if (!settings.mask
                                         .insert(resolve_writable_node(name.as<std::string>()))
                                         .second)
                                    fail("model.invalid_layer",
                                         "Duplicate resolved Model mask node.");
                            req.layer_settings = std::move(settings);
                        }
                        auto played = probe.play(catalog, req, false);
                        if (!played)
                            fail(played.error().code, played.error().message);
                        Json item = Json::object({{"clip", req.clip}});
                        if (req.clip_asset)
                            item["clipAsset"] =
                                Json::object({{"kind", "asset"}, {"id", req.clip_asset->text()}});
                        if (loop_str != "once")
                            item["loopMode"] = loop_str;
                        if (clock_str != "gameplay")
                            item["clock"] = clock_str;
                        if (req.rate != 1.0)
                            item["rate"] = req.rate;
                        if (req.paused)
                            item["paused"] = true;
                        if (req.layer)
                            item["layer"] = req.layer;
                        if (req.layer_settings) {
                            // Preserve explicit policy changes, including a reset to defaults.
                            const auto& settings = *req.layer_settings;
                            if (raw_clip.contains("mode"))
                                item["mode"] = settings.mode == ModelLayerMode::Additive
                                                   ? "additive"
                                                   : "override";
                            if (raw_clip.contains("weight"))
                                item["weight"] = settings.weight;
                            if (raw_clip.contains("mask"))
                                item["mask"] = settings.mask;
                        }
                        lowered_clips.push_back(std::move(item));
                    }
                    if (!lowered_clips.empty())
                        result["clips"] = std::move(lowered_clips);
                }
            }
            return result;
        };
        if (!json_access::value_or(authored, "_controllerSpawnCatalog", false))
            return lower_occurrence(authored, std::nullopt);
        Json catalog =
            Json::object({{"scenes", Json::array()},
                          {"sourceRevision", record.prepared.binding_source.source_revision}});
        if (record.prepared.model.default_scene)
            catalog["defaultScene"] = *record.prepared.model.default_scene;
        const auto& source = record.prepared.binding_source;
        const auto collect_keys = [&](ModelBindingKind kind, std::uint32_t scene,
                                      const std::vector<std::string>& names) {
            Json keys = Json::object();
            std::set<std::string> candidates(names.begin(), names.end());
            for (const auto& binding : record.bindings)
                candidates.insert(binding.key);
            for (const auto& name : candidates)
                if (!name.empty()) {
                    auto resolved = resolve_model_name(source, record.bindings, kind, scene, name);
                    if (resolved)
                        keys[name] = resolved.value().index;
                }
            return keys;
        };
        std::vector<std::string> node_names;
        for (const auto& node : source.nodes)
            node_names.push_back(node.name);
        for (std::uint32_t scene = 0; scene < source.scenes.size(); ++scene) {
            auto model = lower_occurrence(Json::object({{"asset", authored.at("asset")}}), scene);
            const auto subtrees =
                resolve_model_subtrees(source, record.bindings, scene, std::nullopt);
            if (!subtrees)
                fail("model.spawn_catalog", "Unable to resolve full Model scene.");
            Json materials = Json::array();
            std::set<std::uint32_t> unlit_materials;
            for (const auto node : subtrees.value().nodes) {
                std::set<std::uint32_t> slots;
                const auto mesh = record.prepared.model.nodes[node].mesh;
                if (mesh)
                    for (const auto& primitive : record.prepared.model.meshes[*mesh].primitives)
                        if (primitive.material) {
                            slots.insert(*primitive.material);
                            if (record.prepared.model.materials[*primitive.material].unlit)
                                unlit_materials.insert(*primitive.material);
                        }
                materials.push_back(Json::object(
                    {{"node", node}, {"slots", slots}, {"name", source.nodes[node].name}}));
                if (mesh)
                    materials.at(materials.size() - 1)["mesh"] = *mesh;
            }
            Json node_bindings = Json::object();
            for (const auto& binding : record.bindings)
                if (const auto target = resolve_model_name(
                        source, record.bindings, ModelBindingKind::Node, scene, binding.key);
                    target)
                    node_bindings[binding.key] = target.value().index;
            catalog["scenes"].push_back(
                Json::object({{"name", source.scenes[scene].name},
                              {"model", std::move(model)},
                              {"roots", subtrees.value().roots},
                              {"nodeMaterials", std::move(materials)},
                              {"unlitMaterials", unlit_materials},
                              {"rootKeys", collect_keys(ModelBindingKind::Node, scene, node_names)},
                              {"nodeBindings", std::move(node_bindings)},
                              {"textureKeys", collect_keys(ModelBindingKind::Material, scene,
                                                           source.materials)}}));
        }
        return catalog;
    };
}

Json lower_spatial_authoring_project(const Json& project, const NativeMessageProjection& messages,
                                     bool include_archetype_stacks,
                                     const ModelAttachmentLowerer& lower_model,
                                     core::Diagnostics* warnings)
{
    const auto lower_composition_value = [](Json& value) {
        value = lower_spatial_composition_value(std::move(value));
    };
    const auto lower_signal = [&](Json& signal) {
        for (auto& entry : signal.at("payload").object_range())
            if (entry.value().contains("literal"))
                lower_composition_value(entry.value()["literal"]);
    };
    const auto lower_motion_segment = [&](const auto& self, Json& segment) -> void {
        if (segment.contains("clipAsset"))
            segment["clipAsset"] = reference(segment.at("clipAsset"), "asset");
        if (segment.contains("children"))
            for (auto& child : segment["children"].array_range())
                self(self, child);
    };
    const auto lower_track = [&](Json& track) {
        lower_motion_segment(lower_motion_segment, track.at("root"));
        if (track.contains("markers"))
            for (auto& marker : track["markers"].array_range())
                if (marker.contains("signal") && marker["signal"].is_object())
                    lower_signal(marker["signal"]);
    };
    Json reactive_defaults = Json::object();
    if (!object(project, "stages").empty() || !object(project, "compositions").empty() ||
        !object(project, "rooms").empty())
        (void)material_interfaces(project, &reactive_defaults);
    // `nodeKeys` also lists plain glTF names. A socket needs an authored binding, which survives a
    // renamed source Node.
    const auto check_sockets = [&](const Json& owner, const Json& model, const std::string& path) {
        for (const auto& child : array(owner, "children").array_range()) {
            const auto* socket = json_access::member(child, "modelSocket");
            if (!socket || socket->contains("cast"))
                continue;
            const bool bone = socket->contains("bone");
            const auto key = string(*socket, bone ? "bone" : "binding");
            const auto* indices =
                json_access::member(model, bone ? "humanoidBoneKeys" : "nodeKeys");
            const auto asset = owner.at("model").at("asset").at("$ref").at("id").as<std::string>();
            const auto& data = object(project, "assets").at(asset).at("data");
            const bool bound =
                bone || std::ranges::any_of(array(data, "modelBindings").array_range(),
                                            [&](const auto& binding) {
                                                return string(binding, "bindingKey") == key &&
                                                       string(binding, "kind") == "node";
                                            });
            if (bound && indices && indices->contains(key))
                continue;
            throw NativeCompileDiagnostic(
                path + "/children/@" + escape(string(child, "id")) + "/modelSocket/" +
                    (bone ? "bone" : "binding"),
                "model.socket_target",
                bone ? "Model '" + asset + "' has no selected humanoid bone '" + key + "'."
                     : "Model '" + asset + "' has no selected Node binding '" + key + "'.");
        }
    };
    const auto lower_node = [&](const auto& self, Json node, const std::string& path) -> Json {
        if (node.contains("model")) {
            if (!lower_model)
                throw NativeCompileDiagnostic(path + "/model", "model.preparation_required",
                                              "Model requires pinned physical preparation.");
            auto lowered = lower_model(node.at("model"), path + "/model");
            check_sockets(node, lowered, path);
            for (const auto* key : {"castShadows", "receiveShadows"})
                if (node.at("model").contains(key))
                    lowered[key] = node.at("model").at(key);
            node["model"] = std::move(lowered);
        }
        if (node.contains("visual"))
            node["visual"] = visual(node.at("visual"));
        if (node.contains("canvasLayout")) {
            auto& layout = node["canvasLayout"];
            layout["layout"] = reference(layout.at("layout"), "layout");
            if (layout.contains("condition"))
                layout["condition"] = condition(layout.at("condition"));
        }
        if (node.contains("text")) {
            auto& content = node["text"].at("content");
            content = lower_authoring_text(project, messages, content, path + "/text/content");
        }
        const auto lower_application = [&](Json& owner, const char* key = "materialApplication") {
            if (!owner.contains(key))
                return;
            const auto lowered = material_application(owner.at(key));
            owner[key] = Json::object({{"material", lowered.at("material")},
                                       {"parameters", array(lowered, "materialParameters")},
                                       {"textures", array(lowered, "materialTextures")}});
            const auto id = owner[key].at("material").at("id").as<std::string>();
            if (!reactive_defaults.contains(id))
                return;
            auto& parameters = owner[key]["parameters"];
            for (const auto& driver : array(node, "reactiveDrivers").array_range()) {
                if (string(driver, "property") != "materialParameter")
                    continue;
                const auto name = string(driver, "parameter");
                if (!reactive_defaults.at(id).contains(name) ||
                    std::ranges::any_of(parameters.array_range(), [&](const auto& parameter) {
                        return string(parameter, "name") == name;
                    }))
                    continue;
                parameters.push_back(Json::object(
                    {{"name", name},
                     {"type", "float"},
                     {"source",
                      Json::object({{"kind", "literal"},
                                    {"value", Json::object({{"type", "float"},
                                                            {"value", reactive_defaults.at(id).at(
                                                                          name)}})}})}}));
            }
            std::sort(
                parameters.array_range().begin(), parameters.array_range().end(),
                [](const auto& a, const auto& b) { return string(a, "name") < string(b, "name"); });
        };
        lower_application(node);
        lower_application(node, "flattenMaterialApplication");
        if (node.contains("simulationSurface"))
            lower_application(node["simulationSurface"], "material");
        if (node.contains("particleEmitter"))
            for (const auto* key : {"processMaterial", "drawMaterial"})
                lower_application(node["particleEmitter"], key);
        if (node.contains("composition"))
            node["composition"] = reference(node.at("composition"), "composition");
        if (node.contains("controller")) {
            auto& controller = node["controller"];
            controller["script"] = reference(controller.at("script"), "script");
            if (controller.contains("hudLayout"))
                controller["hudLayout"] = reference(controller.at("hudLayout"), "layout");
            if (controller.contains("dependencies"))
                for (const auto& [field, kind] : {std::pair{"assets", "asset"},
                                                  {"models", "asset"},
                                                  {"materials", "material"},
                                                  {"animations", "animation"},
                                                  {"compositions", "composition"},
                                                  {"audio", "asset"},
                                                  {"stages", "stage"}})
                    if (controller["dependencies"].contains(field))
                        for (auto& entry : controller["dependencies"][field].array_range())
                            entry = reference(entry, kind);
        }
        if (node.contains("motion"))
            for (auto& entry : node["motion"].array_range())
                if (entry.contains("track"))
                    entry["track"] = lower_stage_motion_track(entry.at("track"));
        if (node.contains("inputs"))
            for (auto& entry : node["inputs"].object_range())
                lower_composition_value(entry.value());
        if (node.contains("mesh")) {
            auto& mesh = node["mesh"];
            if (mesh.contains("texture"))
                mesh["texture"] = reference(mesh.at("texture"), "asset");
            lower_application(mesh);
        }
        if (node.contains("compositing") && node.at("compositing").contains("mask")) {
            auto& mask = node["compositing"]["mask"];
            if (mask.contains("image"))
                mask["image"] = reference(mask.at("image"), "asset");
        }
        if (node.contains("audioSource"))
            node["audioSource"]["asset"] = reference(node["audioSource"].at("asset"), "asset");
        if (node.contains("deformation")) {
            auto& deformation = node["deformation"];
            if (deformation.contains("influence"))
                deformation["influence"]["image"] =
                    reference(deformation.at("influence").at("image"), "asset");
            const bool flattened = node.contains("flatten") && node.at("flatten").as<bool>();
            const auto& owner = !flattened && node.contains("mesh") ? node.at("mesh") : node;
            const auto* field = flattened ? "flattenMaterialApplication" : "materialApplication";
            if (owner.contains(field) &&
                authored_material_pipeline(
                    project, owner.at(field).at("material").at("id").as<std::string>())
                    .custom_geometry)
                throw NativeCompileDiagnostic(
                    path + "/deformation", "spatial.deformation_custom_vertex",
                    "Deformation moves vertices itself, so the Material cannot have a custom "
                    "vertex or varying shader. On Canvas, flatten a parent group and deform that "
                    "instead.");
        }
        const bool graded =
            node.contains("compositing") && node.at("compositing").contains("colorMatrix") &&
            !authoring::is_identity_color_matrix(node.at("compositing").at("colorMatrix"));
        const bool masked = node.contains("compositing") && node.at("compositing").contains("mask");
        const bool emits =
            node.contains("compositing") && node.at("compositing").contains("emission");
        if (emits && node.at("compositing").at("emission").contains("mask")) {
            auto& mask = node["compositing"]["emission"]["mask"];
            mask["image"] = reference(mask.at("image"), "asset");
        }
        if (graded || masked || emits) {
            const bool flattened = node.contains("flatten") && node.at("flatten").as<bool>();
            const auto& owner = !flattened && node.contains("mesh") ? node.at("mesh") : node;
            const auto* field = flattened ? "flattenMaterialApplication" : "materialApplication";
            if (owner.contains(field)) {
                const auto pipeline = authored_material_pipeline(
                    project, owner.at(field).at("material").at("id").as<std::string>());
                if (emits && (pipeline.custom_output || pipeline.engine_3d))
                    throw NativeCompileDiagnostic(
                        path + "/compositing/emission", "spatial.emission_material",
                        "Emission cannot process a custom fragment or Engine3D Material. "
                        "On Canvas, apply emission to a flattened parent instead.");
                if (pipeline.custom_output && graded)
                    throw NativeCompileDiagnostic(
                        path + "/compositing/colorMatrix", "spatial.color_matrix_custom_fragment",
                        "A Color Matrix cannot be applied automatically to a custom shader. "
                        "Flatten a parent group and grade that instead.");
                if (pipeline.custom_output)
                    throw NativeCompileDiagnostic(
                        path + "/compositing/mask", "spatial.visual_mask_custom_fragment",
                        "A Visual Mask cannot be applied automatically to a custom shader. "
                        "Flatten a parent group and mask that instead.");
                if (masked && pipeline.engine_3d &&
                    pipeline.alpha_mode.value_or("opaque") != "blend")
                    throw NativeCompileDiagnostic(
                        path + "/compositing/mask", "spatial.visual_mask_requires_transparency",
                        "A Visual Mask requires a Material with alpha mode blend.");
            }
        }
        // Opaque and masked Engine3D pipelines own their depth and coverage policy.
        if (node.contains("compositing") && node.at("compositing").contains("blendMode")) {
            const auto mode = string(node.at("compositing"), "blendMode");
            if (warnings && emits && (mode == "screen" || mode == "multiply"))
                warnings->push_back({.code = "spatial.emission_limited",
                                     .message = "Screen and Multiply limit emission by clamping "
                                                "source highlights before blending.",
                                     .severity = core::ErrorSeverity::Warning,
                                     .json_pointer = path + "/compositing/blendMode"});
            const auto rule =
                std::ranges::find_if(stage_node_registry::blend_modes,
                                     [&](const auto& candidate) { return candidate.id == mode; });
            const auto& owner = node.contains("mesh") ? node.at("mesh") : node;
            if (rule != stage_node_registry::blend_modes.end() && rule->requires_transparent_mesh &&
                owner.contains("materialApplication")) {
                const auto pipeline = authored_material_pipeline(
                    project,
                    owner.at("materialApplication").at("material").at("id").as<std::string>());
                if (pipeline.engine_3d && pipeline.alpha_mode.value_or("opaque") != "blend")
                    throw NativeCompileDiagnostic(
                        path + "/compositing/blendMode", "spatial.blend_mode_requires_transparency",
                        "Blend Mode requires a Material with alpha mode blend.");
            }
        }
        if (node.contains("layoutSurface")) {
            auto& surface = node["layoutSurface"];
            surface["layout"] = reference(surface.at("layout"), "layout");
            lower_application(surface);
        }
        if (node.contains("dropSurface")) {
            auto& surface = node["dropSurface"];
            if (surface.contains("mask"))
                surface["mask"] = reference(surface.at("mask"), "asset");
            if (surface.contains("depthMask"))
                surface["depthMask"]["image"] =
                    reference(surface["depthMask"].at("image"), "asset");
        }
        const auto lower_region = [&](Json& region) {
            if (region.contains("alphaMask"))
                region["alphaMask"] = reference(region.at("alphaMask"), "asset");
            if (region.contains("target"))
                region["target"]["room"] = reference(region.at("target").at("room"), "room");
            if (region.contains("signal"))
                lower_signal(region["signal"]);
            if (region.contains("highlight"))
                region["highlight"] = highlight(region.at("highlight"));
        };
        if (node.contains("inputRegion"))
            lower_region(node["inputRegion"]);
        if (node.contains("inputRegions"))
            for (auto& region : node["inputRegions"].array_range())
                lower_region(region);
        if (node.contains("children"))
            for (auto& child : node["children"].array_range()) {
                const auto child_path = path + "/children/@" + escape(string(child, "id"));
                child = self(self, std::move(child), child_path);
            }
        return node;
    };
    const auto lower_definition = [&](Json lowered, const std::string& id,
                                      const std::string& source_path) {
        lowered.erase("kind");
        lowered["id"] = id;
        if (lowered.contains("cast"))
            for (auto& entry : lowered["cast"].array_range()) {
                entry["character"] = reference(entry.at("character"), "character");
                entry["condition"] = condition(entry.at("condition"));
            }
        if (lowered.contains("motionTracks") && lowered.at("motionTracks").empty())
            lowered.erase("motionTracks");
        if (lowered.contains("motionTracks"))
            for (auto& track : lowered["motionTracks"].array_range())
                lower_track(track);
        if (lowered.contains("inputs")) {
            for (auto& input : lowered["inputs"].object_range())
                lower_composition_value(input.value().at("default"));
            if (lowered["inputs"].empty())
                lowered.erase("inputs");
        }
        if (lowered.contains("signals") && lowered["signals"].empty())
            lowered.erase("signals");
        if (lowered.contains("surfaces") && lowered["surfaces"].empty())
            lowered.erase("surfaces");
        if (lowered.contains("outputs")) {
            for (auto& output : lowered["outputs"].array_range()) {
                if (!output.contains("postprocess"))
                    continue;
                if (output["postprocess"].empty()) {
                    output.erase("postprocess");
                    continue;
                }
                for (auto& pass : output["postprocess"].array_range()) {
                    const auto lowered_pass = material_application(pass);
                    const bool unscaled = optional(pass, "clock") == "unscaled";
                    pass = Json::object({{"material", lowered_pass.at("material")},
                                         {"parameters", array(lowered_pass, "materialParameters")},
                                         {"textures", array(lowered_pass, "materialTextures")}});
                    if (unscaled)
                        pass["clock"] = "unscaled";
                }
            }
        }
        for (auto& node : lowered["nodes"].array_range()) {
            const auto path = source_path + "/nodes/@" + escape(string(node, "id"));
            node = lower_node(lower_node, std::move(node), path);
        }
        const auto check_cast_sockets = [&](const auto& self, const Json& list,
                                            const std::vector<std::string>& parent_path,
                                            const std::string& base) -> void {
            for (const auto& node : list.array_range()) {
                const auto node_path = base + "/@" + escape(string(node, "id"));
                if (const auto* socket = json_access::member(node, "modelSocket");
                    socket && socket->contains("cast")) {
                    const auto socket_path = node_path + "/modelSocket";
                    const auto cast_id = string(*socket, "cast");
                    if (optional(lowered, "space") != "world-3d")
                        throw NativeCompileDiagnostic(
                            socket_path + "/cast", "model.socket_parent",
                            "A cast Model Socket requires a World3D Stage.");
                    const Json* matched_cast = nullptr;
                    if (lowered.contains("cast"))
                        for (const auto& entry : lowered["cast"].array_range())
                            if (string(entry, "id") == cast_id) {
                                matched_cast = &entry;
                                break;
                            }
                    std::vector<std::string> entry_path;
                    if (matched_cast)
                        for (const auto& seg : array(*matched_cast, "node").array_range())
                            entry_path.push_back(seg.as<std::string>());
                    if (!matched_cast || parent_path.empty() || entry_path != parent_path)
                        throw NativeCompileDiagnostic(
                            socket_path + "/cast", "model.socket_cast",
                            "A cast Model Socket requires its Stage Cast entry on the immediate "
                            "parent anchor.");
                    const auto char_id = matched_cast->at("character").at("id").as<std::string>();
                    const auto& characters = object(project, "characters");
                    if (const auto* char_record = json_access::member(characters, char_id)) {
                        const auto& char_data = char_record->at("data");
                        const auto profile_id = matched_cast->contains("profileId")
                                                    ? string(*matched_cast, "profileId")
                                                    : string(char_data.at("defaults"), "profileId");
                        for (const auto& prof : array(char_data, "profiles").array_range()) {
                            if (string(prof, "id") != profile_id ||
                                json_access::value_or(prof, "kind", std::string("layered-2d")) !=
                                    "model-3d")
                                continue;
                            const bool bone = socket->contains("bone");
                            const auto key = string(*socket, bone ? "bone" : "binding");
                            const auto asset =
                                prof.at("asset").at("$ref").at("id").as<std::string>();
                            const auto& data = object(project, "assets").at(asset).at("data");
                            if (!bone) {
                                const bool bound = std::ranges::any_of(
                                    array(data, "modelBindings").array_range(),
                                    [&](const auto& binding) {
                                        return string(binding, "bindingKey") == key &&
                                               string(binding, "kind") == "node";
                                    });
                                if (!bound)
                                    throw NativeCompileDiagnostic(
                                        socket_path + "/binding", "model.socket_target",
                                        "Model '" + asset + "' has no selected Node binding '" +
                                            key + "'.");
                            }
                            if (lower_model) {
                                Json model_ref = Json::object({{"asset", prof.at("asset")}});
                                if (prof.contains("scene"))
                                    model_ref["scene"] = prof.at("scene");
                                if (prof.contains("roots"))
                                    model_ref["roots"] = prof.at("roots");
                                const auto lowered_model = lower_model(model_ref, socket_path);
                                const auto* indices = json_access::member(
                                    lowered_model, bone ? "humanoidBoneKeys" : "nodeKeys");
                                if (!indices || !indices->contains(key))
                                    throw NativeCompileDiagnostic(
                                        socket_path + (bone ? "/bone" : "/binding"),
                                        "model.socket_target",
                                        bone ? "Model '" + asset +
                                                   "' has no selected humanoid bone '" + key + "'."
                                             : "Model '" + asset +
                                                   "' has no selected Node binding '" + key + "'.");
                            }
                        }
                    }
                }
                if (node.contains("children")) {
                    auto next_path = parent_path;
                    next_path.push_back(string(node, "id"));
                    self(self, node.at("children"), next_path, node_path + "/children");
                }
            }
        };
        check_cast_sockets(check_cast_sockets, lowered["nodes"], {}, source_path + "/nodes");
        return lowered;
    };
    Json result = Json::object();
    for (const auto* family : {"stages", "compositions"}) {
        const auto& records = object(project, family);
        if (records.empty())
            continue;
        auto& output = result[family] = Json::array();
        for (const auto& [id, record] : records.object_range()) {
            output.push_back(lower_definition(
                record.at("data"), id, std::string("/") + family + "/" + escape(id) + "/data"));
        }
    }
    for (const auto& [id, record] : object(project, "motion-tracks").object_range()) {
        Json lowered = record.at("data");
        lowered.erase("kind");
        lowered["id"] = id;
        lower_track(lowered);
        if (!result.contains("motionTracks"))
            result["motionTracks"] = Json::array();
        result["motionTracks"].push_back(std::move(lowered));
    }
    const auto lower_room_stack = [&](const std::string& id, bool archetype) {
        const auto data = effective_room_authoring_data(project, id, archetype);
        const auto* stacks = archetype ? "roomArchetypeStageMounts" : "roomStageMounts";
        const auto* drops = archetype ? "roomArchetypeDropSurfaces" : "roomDropSurfaces";
        const auto base = archetype ? "/archetypes/" + escape(id) + "/configuration"
                                    : "/rooms/" + escape(id) + "/data";
        if (data.contains("dropSurfaces"))
            result[drops][id] = data.at("dropSurfaces");
        if (!data.contains("stages"))
            return;
        auto mounts = data.at("stages");
        std::size_t mount_index = 0;
        for (auto& mount : mounts.array_range()) {
            if (mount.contains("inline")) {
                const auto& inline_data = mount.at("inline");
                const auto local = string(inline_data, "id");
                const auto synthetic =
                    std::string(archetype ? "archetype:" : "room:") + id + ":" + local;
                const auto normalized =
                    authoring::normalize_inline_stage_data(json_access::dump(inline_data));
                if (!normalized.accepted)
                    throw std::runtime_error("Invalid inline Stage at " + base + "/stages/" +
                                             std::to_string(mount_index));
                if (!result.contains("stages"))
                    result["stages"] = Json::array();
                result["stages"].push_back(
                    lower_definition(json_access::parse(normalized.effective_json).value(),
                                     synthetic, base + "/stages/@" + escape(local) + "/inline"));
                mount.erase("inline");
                mount["slotId"] = local;
                mount["stage"] = Json::object({{"kind", "stage"}, {"id", synthetic}});
            } else
                mount["stage"] = reference(mount.at("stage"), "stage");
            if (mount.contains("signalBindings") && mount["signalBindings"].empty())
                mount.erase("signalBindings");
            if (mount.contains("slotClaims"))
                for (auto& claim : mount["slotClaims"].array_range()) {
                    if (claim.contains("label"))
                        claim["label"] = lower_authoring_text(
                            project, messages, claim.at("label"),
                            base + "/stages/@" + escape(string(mount, "slotId")) + "/slotClaims/@" +
                                escape(string(claim, "placementId")) + "/label");
                    if (claim.contains("occupants"))
                        for (auto& occupant : claim["occupants"].array_range()) {
                            occupant["interactable"] =
                                reference(occupant.at("interactable"), "interactable");
                            occupant["condition"] = condition(occupant.at("condition"));
                        }
                }
            if (data.contains("regionBindings")) {
                for (const auto& binding : data.at("regionBindings").array_range()) {
                    if (binding.at("slotId") != mount.at("slotId"))
                        continue;
                    auto lowered = binding;
                    lowered.erase("slotId");
                    lowered["target"] = hotspot_target(binding.at("target"));
                    if (!mount.contains("regionBindings"))
                        mount["regionBindings"] = Json::array();
                    mount["regionBindings"].push_back(std::move(lowered));
                }
            }
            ++mount_index;
        }
        result[stacks][id] = std::move(mounts);
    };
    for (const auto& [id, record] : object(project, "rooms").object_range()) {
        (void)record;
        lower_room_stack(id, false);
    }
    if (include_archetype_stacks)
        for (const auto& [id, record] : object(project, "archetypes").object_range())
            if (string(record.at("data"), "instanceKind") == "room")
                lower_room_stack(id, true);
    if (project.contains("sessionStages") && !project.at("sessionStages").empty()) {
        auto mounts = project.at("sessionStages");
        for (auto& mount : mounts.array_range())
            mount["stage"] = reference(mount.at("stage"), "stage");
        result["sessionStages"] = std::move(mounts);
    }
    return result;
}
} // namespace noveltea::cli
