#include "native_authoring_shared.hpp"
#include <noveltea/core/model_playback.hpp>
#include <noveltea/core/model_playback_catalog.hpp>
#include <noveltea/core/prepared_model_codec.hpp>
#if NOVELTEA_ENABLE_OZZ_ANIMATION
#include "model_ozz_conversion.hpp"
#endif
#include "contracts.hpp"
#include "native_authoring_messages.hpp"
#include "native_authoring_resources.hpp"
#include "native_compiled_project.hpp"
#include "model_preparation.hpp"
#include "source_authority.hpp"
#include "embedded_material_registry.hpp"
#include <noveltea/core/player_bootstrap.hpp>

#include <algorithm>
#include <cctype>
#include <functional>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::cli {
namespace {
using Json = nlohmann::json;

const Json& object(const Json& value, std::string_view key)
{
    static const Json empty = Json::object();
    auto it = value.is_object() ? value.find(std::string(key)) : value.end();
    return it != value.end() && it->is_object() ? *it : empty;
}

const Json& array(const Json& value, std::string_view key)
{
    static const Json empty = Json::array();
    auto it = value.is_object() ? value.find(std::string(key)) : value.end();
    return it != value.end() && it->is_array() ? *it : empty;
}

Json optional(const Json& value, std::string_view key)
{
    return value.is_object() && value.contains(std::string(key)) ? value.at(std::string(key))
                                                                 : Json(nullptr);
}

std::string string(const Json& value, std::string_view key)
{
    const auto item = optional(value, key);
    return item.is_string() ? item.get<std::string>() : std::string{};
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
    return {{"kind", kind}, {"id", object(ref, "$ref").at("id")}};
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
    for (const auto& element : source)
        result.push_back(transform(element));
    return result;
}

Json sorted_strings(const Json& values)
{
    Json output = values;
    std::sort(output.begin(), output.end());
    return output;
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
                {{"markup", "plain"}, {"source", {{"kind", "inline"}, {"text", label}}}}, path);
}

Json property_value(const Json& project, const NativeMessageProjection& messages, const Json& value)
{
    return lower_authoring_message_value(project, messages, value);
}

Json material_overrides(const Json& app)
{
    Json result = Json::object();
    Json parameters = Json::array();
    for (const auto& [name, override] : object(app, "parameters").items()) {
        Json source = override.at("source");
        if (source.at("kind") == "literal") {
            if (source.at("value").is_null())
                throw std::runtime_error("Validated Material literal cannot lower a null value.");
            Json value = source.at("value");
            if (override.at("type") == "color" && value.is_array() && value.size() == 4)
                value = {
                    {"r", value.at(0)}, {"g", value.at(1)}, {"b", value.at(2)}, {"a", value.at(3)}};
            source["value"] = {{"type", override.at("type")}, {"value", value}};
        }
        parameters.push_back({{"name", name}, {"type", override.at("type")}, {"source", source}});
    }
    if (!parameters.empty())
        result["materialParameters"] = std::move(parameters);
    Json textures = Json::array();
    for (const auto& [name, override] : object(app, "textures").items())
        textures.push_back({{"name", name}, {"source", reference(override.at("source"), "asset")}});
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
        return {{"kind", "image"}, {"image", reference(source.at("image"), "asset")}};
    if (string(source, "kind") == "animation")
        return {{"kind", "animation"},
                {"animation", reference(source.at("animation"), "animation")},
                {"motionId", optional(source, "motionId")},
                {"playback", optional(source, "playback")}};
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
    for (auto& [key, value] : result.items()) {
        if (key != "kind" && value.is_object() && !value.contains("$ref"))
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
        return {{"kind", "lua-predicate"}, {"source", source.at("source")}};
    if (kind == "not")
        return {{"kind", "not"}, {"condition", condition(source.at("condition"))}};
    if (kind == "all" || kind == "any") {
        return {{"kind", kind}, {"conditions", map_array(array(source, "conditions"), condition)}};
    }
    if (kind == "variable-comparison") {
        Json result{{"kind", "global-property-comparison"},
                    {"property", reference(source.at("variable"), "property")},
                    {"operator", source.at("operator")}};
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
    Json result{{"id", prop.at("id")},
                {"label", prop.value("label", string(prop, "id"))},
                {"description", prop.value("description", "")},
                {"type", prop.at("type")},
                {"nullable", prop.at("nullable")},
                {"enumValues", array(prop, "enumValues")}};
    if (include_default && prop.contains("defaultValue"))
        result["defaultValue"] = property_value(project, messages, prop.at("defaultValue"));
    return result;
}

Json property_base(const Json& project, const NativeMessageProjection& messages,
                   const std::string& id, const Json& record)
{
    Json assignments = Json::array();
    for (const auto& p : array(record, "localProperties"))
        assignments.push_back({{"propertyId", p.at("id")},
                               {"value", property_value(project, messages, p.at("value"))}});
    return {{"id", id},
            {"traits", sorted_strings(array(record, "traits"))},
            {"propertyAssignments", assignments}};
}

Json inventory(const Json& value)
{
    auto owner = operand(value.at("owner"));
    return {{"owner", owner},
            {"inventoryId",
             string(owner, "kind") == "project" ? Json("player") : value.at("inventoryId")}};
}

Json location(const Json& value)
{
    const auto kind = string(value, "kind");
    if (kind == "unplaced")
        return {{"kind", kind}};
    if (kind == "room")
        return {{"kind", kind}, {"room", reference(value.at("room"), "room")}};
    if (kind == "inventory")
        return {{"kind", kind}, {"inventory", inventory(value.at("inventory"))}};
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
        result["shape"] = {{"kind", "rect"}, {"bounds", source.at("shape").at("bounds")}};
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
        return {{"kind", "asset"}, {"asset", reference(source.at("sourceAsset"), "asset")}};
    return {{"kind", "inline"}, {"text", source.at("sourceText")}};
}

Json state_shape(const Json& source)
{
    Json result{{"type", source.at("type")},
                {"nullable", source.at("nullable")},
                {"hasDefault", source.contains("defaultValue")},
                {"defaultValue", optional(source, "defaultValue")}};
    if (string(source, "type") == "array")
        result["items"] = state_shape(source.at("items"));
    else if (string(source, "type") == "object") {
        Json fields = Json::array();
        for (const auto& [id, field] : object(source, "fields").items())
            fields.push_back({{"id", id},
                              {"required", field.at("required")},
                              {"shape", state_shape(field.at("shape"))}});
        result["fields"] = std::move(fields);
    }
    return result;
}

Json layout_contract(const Json& source)
{
    Json inputs = Json::array(), signals = Json::array();
    for (const auto& [id, input] : object(source, "inputs").items())
        inputs.push_back({{"id", id},
                          {"type", input.at("type")},
                          {"nullable", input.at("nullable")},
                          {"hasDefault", input.contains("defaultValue")},
                          {"defaultValue", optional(input, "defaultValue")}});
    for (const auto& [id, signal] : object(source, "signals").items()) {
        Json fields = Json::array();
        for (const auto& [field_id, field] : object(signal, "fields").items())
            fields.push_back({{"id", field_id},
                              {"type", field.at("type")},
                              {"nullable", field.at("nullable")},
                              {"required", field.at("required")}});
        signals.push_back({{"id", id}, {"fields", fields}});
    }
    return {{"inputs", inputs},
            {"signals", signals},
            {"state", optional(source, "state").is_null() ? Json(nullptr)
                                                          : state_shape(source.at("state"))}};
}

Json layouts(const Json& project, const NativeMessageProjection& messages)
{
    Json result = Json::array();
    for (const auto& [id, record] : object(project, "layouts").items()) {
        const auto& data = record.at("data");
        const auto contract = layout_contract(object(data, "contract"));
        Json entry{{"id", id},
                   {"kind", data.at("layoutKind")},
                   {"target", data.at("target")},
                   {"scalePolicy", optional(data, "scalePolicy").is_null()
                                       ? Json{{"ui", (string(data, "target") == "scene-overlay" ||
                                                      string(data, "target") == "room-overlay" ||
                                                      string(data, "target") == "custom-overlay")
                                                         ? "ignore"
                                                         : "inherit"},
                                              {"text", "inherit"}}
                                       : data.at("scalePolicy")},
                   {"rml", layout_source(data.at("rml"))},
                   {"rcss", layout_source(data.at("rcss"))},
                   {"lua", {{"kind", "inline"}, {"text", data.at("lua").at("sourceText")}}},
                   {"script",
                    {{"enabled", data.at("script").at("enabled")},
                     {"namespace", optional(data.at("script"), "namespace")}}},
                   {"mount",
                    {{"defaultParent", optional(data.at("mount"), "defaultParent")},
                     {"scopedStyles", data.at("mount").at("scopedStyles")}}}};
        if (!contract.at("inputs").empty() || !contract.at("signals").empty() ||
            !contract.at("state").is_null())
            entry["contract"] = contract;
        const auto rml_path = "/layouts/" + escape(id) + "/data/rml/sourceText";
        if (entry["rml"].at("kind") == "inline" && messages.rewritten_rml.contains(rml_path))
            entry["rml"]["text"] = messages.rewritten_rml.at(rml_path);
        const auto lua_path = "/layouts/" + escape(id) + "/data/lua/sourceText";
        if (messages.rewritten_sources.contains(lua_path))
            entry["lua"]["text"] = messages.rewritten_sources.at(lua_path);
        Json dependencies{{"scripts", Json::array()}};
        const auto& authored = object(data, "dependencies");
        for (const auto* name : {"images", "fonts", "stylesheets", "data"})
            dependencies[name] = map_array(array(authored, name),
                                           [](const Json& ref) { return reference(ref, "asset"); });
        dependencies["materials"] = map_array(array(authored, "materials"), [](const Json& app) {
            return material_application(app);
        });
        for (const auto& path : array(authored, "scripts"))
            dependencies["scripts"].push_back("project:/" + path.get<std::string>());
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
    for (auto& cursor : result["cursors"]["named"])
        cursor["image"] = reference(cursor.at("image"), "asset");
    const auto& inventory_settings = source.at("inventory");
    result["inventory"] = {
        {"playerInventory", nullptr},
        {"defaultLayout", reference(optional(inventory_settings, "defaultLayout"), "layout")}};
    result["interaction"] = {
        {"defaultVerbMenuLayout",
         reference(optional(source.at("interaction"), "defaultVerbMenuLayout"), "layout")}};
    const auto& title = source.at("titleScreen");
    result["titleScreen"] = {{"titleImage", reference(optional(title, "titleImage"), "asset")},
                             {"showProjectTitle", title.at("showProjectTitle")},
                             {"showAuthor", title.at("showAuthor")},
                             {"subtitle", label_text(project, messages, title.at("subtitle"),
                                                     "/settings/titleScreen/subtitle")},
                             {"startLabel", label_text(project, messages, title.at("startLabel"),
                                                       "/settings/titleScreen/startLabel")}};
    result["roomNavigationTransition"] =
        navigation_transition(source.at("presentation").at("roomNavigationTransition"));
    Json system = Json::array();
    const auto& system_layouts = object(source.at("ui"), "systemLayouts");
    for (const auto* role :
         {"title", "game-hud", "pause-menu", "save-menu", "load-menu", "settings-menu", "text-log",
          "modal", "debug-overlay", "command-builder", "scene-text", "scene-choice", "dialogue",
          "licenses"})
        system.push_back(
            {{"role", role}, {"layout", reference(optional(system_layouts, role), "layout")}});
    result["systemLayouts"] = std::move(system);
    return result;
}

Json traits(const Json& project, const NativeMessageProjection& messages)
{
    Json result = Json::array();
    for (const auto& [id, trait] : object(project, "traits").items())
        result.push_back(
            {{"id", id},
             {"label", trait.at("label")},
             {"description", trait.value("description", "")},
             {"ownerKinds", sorted_strings(array(trait, "ownerKinds"))},
             {"properties", map_array(array(trait, "properties"), [&](const Json& prop) {
                  return owner_contract(project, messages, prop, true);
              })}});
    return result;
}

Json properties(const Json& project, const NativeMessageProjection& messages)
{
    Json result = Json::array();
    for (const auto& [family, kind] : {std::pair{"rooms", "room"}, {"characters", "character"}})
        for (const auto& [id, record] : object(project, family).items()) {
            std::set<std::string> seen;
            const auto add = [&](const Json& prop) {
                const auto property_id = prop.at("id").get<std::string>();
                if (!seen.insert(property_id).second)
                    return;
                Json owner{{"kind", kind}, {kind, Json{{"kind", kind}, {"id", id}}}};
                Json item = owner_contract(project, messages, prop, false);
                item.erase("defaultValue");
                item["owner"] = std::move(owner);
                item["scope"] = "identity";
                result.push_back(std::move(item));
            };
            for (const auto& prop : array(record, "localProperties"))
                add(prop);
            for (const auto& trait_id : array(record, "traits")) {
                const auto& trait = object(object(project, "traits"), trait_id.get<std::string>());
                const auto& allowed = array(trait, "ownerKinds");
                if (std::find(allowed.begin(), allowed.end(), Json(kind)) == allowed.end())
                    continue;
                for (const auto& prop : array(trait, "properties"))
                    add(prop);
            }
        }
    return result;
}

Json scene(const Json& project, const NativeMessageProjection& messages, const std::string& id,
           const Json& data)
{
    Json inputs = Json::array();
    for (const auto& input : array(data, "inputs")) {
        Json item{{"id", input.at("id")},
                  {"label", input.at("label")},
                  {"type", input.at("type")},
                  {"nullable", input.at("nullable")}};
        if (input.contains("defaultValue"))
            item["defaultValue"] = input.at("defaultValue");
        inputs.push_back(std::move(item));
    }
    const auto& stage = data.at("stage");
    Json lowered_stage;
    if (stage.at("kind") == "inherited")
        lowered_stage = {{"kind", "inherited"}};
    else if (stage.at("kind") == "staged-room")
        lowered_stage = {{"kind", "staged-room"}, {"room", reference(stage.at("room"), "room")}};
    else {
        const auto& background = stage.at("background");
        Json lowered_background = material_application(optional(background, "materialApplication"));
        lowered_background["asset"] = reference(optional(background, "asset"), "asset");
        lowered_background["color"] = background.at("color");
        lowered_background["fit"] = background.at("fit");
        lowered_stage = {{"kind", "blank"},
                         {"background", lowered_background},
                         {"layout", reference(optional(stage, "layout"), "layout")}};
    }
    return {{"id", id},
            {"displayName", label_text(project, messages, data.at("displayName"),
                                       "/scenes/" + escape(id) + "/data/displayName")},
            {"inputs", inputs},
            {"outcomes", array(data, "outcomes")},
            {"stage", lowered_stage}};
}

Json dialogue(const Json& project, const NativeMessageProjection& messages, const std::string& id,
              const Json& data)
{
    return {{"id", id},
            {"displayName", label_text(project, messages, data.at("displayName"),
                                       "/dialogues/" + escape(id) + "/data/displayName")},
            {"defaultSpeaker", reference(optional(data, "defaultSpeaker"), "character")},
            {"stageSlots", Json::array()},
            {"mediaSlots", Json::array()},
            {"settings", data.at("settings")}};
}

Json verb(const Json& project, const NativeMessageProjection& messages, const std::string& id,
          const Json& data)
{
    Json slots = Json::array(), offers = Json::array();
    const auto root = "/verbs/" + escape(id) + "/data/";
    for (const auto& slot : array(data, "slots")) {
        const auto prefix = root + "slots/@" + string(slot, "id") + "/";
        slots.push_back({{"id", slot.at("id")},
                         {"label", text(project, messages, slot.at("label"), prefix + "label")},
                         {"prompt", text(project, messages, slot.at("prompt"), prefix + "prompt")},
                         {"selectors", map_array(array(slot, "selectors"), selector)}});
    }
    for (const auto& offer : array(data, "offers"))
        offers.push_back({{"id", offer.at("id")},
                          {"slotId", offer.at("slotId")},
                          {"selectors", map_array(array(offer, "selectors"), selector)},
                          {"rank", offer.at("rank")},
                          {"primary", offer.at("primary")}});
    return {{"id", id},
            {"slots", slots},
            {"bindingOrder", array(data, "bindingOrder")},
            {"actionText", text(project, messages, data.at("actionText"), root + "actionText")},
            {"completedCommandText", text(project, messages, data.at("completedCommandText"),
                                          root + "completedCommandText")},
            {"offers", offers}};
}

Json layer(const Json& source, bool optional_fields = false)
{
    Json result{{"layerId", source.at("layerId")}};
    for (const auto* field : {"offset", "scale", "anchor", "visible"})
        if (!optional_fields || source.contains(field))
            result[field] = source.at(field);
    if (!optional_fields || source.contains("visual"))
        result["visual"] = visual(optional(source, "visual"));
    if (!optional_fields || source.contains("materialApplication"))
        result.update(material_application(optional(source, "materialApplication")));
    return result;
}

Json character_model_materials(const Json& source)
{
    Json result = Json::object();
    for (auto it = source.begin(); it != source.end(); ++it) {
        const auto lowered = material_application(it.value());
        result[it.key()] = {{"material", lowered.at("material")},
                            {"parameters", array(lowered, "materialParameters")},
                            {"textures", array(lowered, "materialTextures")}};
    }
    return result;
}

Json profile(const Json& source)
{
    if (source.value("kind", "layered-2d") == "model-3d") {
        auto result = source;
        result.erase("label");
        result["asset"] = reference(source.at("asset"), "asset");
        for (auto& pose : result.at("poses")) {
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
    for (const auto& item : array(source, "layers"))
        layers.push_back({{"id", item.at("id")}, {"role", item.at("role")}});
    for (const auto& pose : array(source, "poses"))
        poses.push_back({{"id", pose.at("id")},
                         {"layers", map_array(array(pose, "layers"),
                                              [](const Json& item) { return layer(item); })}});
    Json result{{"id", source.at("id")},
                {"layers", layers},
                {"defaultPoseId", source.at("defaultPoseId")},
                {"poses", poses}};
    if (!array(source, "animationClips").empty()) {
        result["animationClips"] = map_array(array(source, "animationClips"), [](const Json& clip) {
            Json frames = Json::array();
            for (const auto& frame : array(clip, "frames"))
                frames.push_back(
                    {{"durationMs", frame.at("durationMs")},
                     {"layers", map_array(array(frame, "layers"),
                                          [](const Json& item) { return layer(item, true); })}});
            return Json{{"id", clip.at("id")}, {"clock", clip.at("clock")}, {"frames", frames}};
        });
    }
    const auto& automatic = object(source, "automaticAnimations");
    if (!optional(automatic, "blink").is_null() || !optional(automatic, "speaking").is_null())
        result["automaticAnimations"] = {{"blink", optional(automatic, "blink")},
                                         {"speaking", optional(automatic, "speaking")}};
    return result;
}

Json appearance(const Json& source)
{
    Json profiles = Json::array();
    for (const auto& profile : array(source, "profiles")) {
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
        for (const auto& layer_source : array(profile, "layers")) {
            Json value{{"layerId", layer_source.at("layerId")}};
            if (layer_source.contains("visual"))
                value["visual"] = visual(layer_source.at("visual"));
            if (layer_source.contains("materialApplication"))
                value.update(material_application(layer_source.at("materialApplication")));
            if (layer_source.contains("visible"))
                value["visible"] = layer_source.at("visible");
            layers.push_back(std::move(value));
        }
        profiles.push_back({{"profileId", profile.at("profileId")}, {"layers", layers}});
    }
    return {{"id", source.at("id")}, {"profiles", profiles}};
}

Json character_data(const Json& project, const NativeMessageProjection& messages,
                    const std::string& path, const Json& data, bool archetype,
                    bool presentation_only = false)
{
    Json defaults{{"profileId", data.at("defaults").at("profileId")},
                  {"expressionId", data.at("defaults").at("expressionId")},
                  {"appearanceId", data.at("defaults").at("appearanceId")}};
    const auto idle = optional(data.at("defaults"), "idleId");
    if (idle.is_string() && !idle.get<std::string>().empty())
        defaults["idleId"] = idle;
    Json result{
        {"displayName",
         presentation_only
             ? Json{{"markup", "plain"}, {"source", {{"kind", "inline"}, {"text", ""}}}}
             : label_text(project, messages, data.at("displayName"), path + "/displayName")},
        {"dialogue", data.at("dialogue")},
        {"defaults", defaults},
        {"profiles", map_array(array(data, "profiles"), profile)},
        {"expressions", map_array(array(data, "expressions"), appearance)},
        {"appearances", map_array(array(data, "appearances"), appearance)},
        {"inventories", presentation_only ? Json::array() : array(data, "inventories")}};
    if (!array(data, "gestures").empty()) {
        result["gestures"] = map_array(array(data, "gestures"), [](const Json& gesture) {
            Json profiles = Json::array();
            for (const auto& p : array(gesture, "profiles")) {
                Json cues = Json::array();
                for (const auto& cue : array(p, "cues")) {
                    if (cue.at("kind") == "presentation")
                        cues.push_back({{"kind", "presentation"},
                                        {"id", cue.at("id")},
                                        {"atMs", cue.at("atMs")},
                                        {"event", cue.at("event")}});
                    else
                        cues.push_back({{"kind", "audio"},
                                        {"id", cue.at("id")},
                                        {"atMs", cue.at("atMs")},
                                        {"asset", reference(cue.at("asset"), "asset")},
                                        {"gain", cue.at("gain")},
                                        {"pan", cue.at("pan")}});
                }
                auto result = p;
                if (p.contains("clipAsset"))
                    result["clipAsset"] = reference(p.at("clipAsset"), "asset");
                result["cues"] = std::move(cues);
                profiles.push_back(std::move(result));
            }
            return Json{{"id", gesture.at("id")}, {"profiles", profiles}};
        });
    }
    if (!array(data, "idles").empty()) {
        result["idles"] = map_array(array(data, "idles"), [](const Json& idle) {
            Json result{{"id", idle.at("id")},
                        {"kind", idle.at("kind")},
                        {"amplitude", idle.at("amplitude")},
                        {"periodMs", idle.at("periodMs")},
                        {"clock", idle.at("clock")}};
            if (!array(idle, "profiles").empty()) {
                result["profiles"] = idle.at("profiles");
                for (auto& mapping : result["profiles"])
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
    Json result{
        {"displayName",
         label_text(project, messages, data.at("displayName"), path + "/displayName")},
        {"description", text(project, messages, data.at("description"), path + "/description")}};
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
    for (const auto& hook : array(data, "scriptHooks")) {
        auto exported = string(hook.at("handler"), "export");
        const auto first = exported.find_first_not_of(" \t\r\n");
        const auto last = exported.find_last_not_of(" \t\r\n");
        exported = first == std::string::npos ? "" : exported.substr(first, last - first + 1);
        script_hooks.push_back({{"hook", hook.at("hook")},
                                {"handler",
                                 {{"module", reference(hook.at("handler").at("module"), "script")},
                                  {"export", exported}}}});
    }
    result["scriptHooks"] = script_hooks;
    Json exits = Json::array();
    for (const auto& exit : array(data, "exits")) {
        Json transition = optional(exit, "transition");
        exits.push_back({{"id", exit.at("id")},
                         {"label", label_text(project, messages, exit.at("label"),
                                              path + "/exits/@" + string(exit, "id") + "/label")},
                         {"direction", exit.at("direction")},
                         {"target", reference(exit.at("target"), "room")},
                         {"condition", condition(exit.at("condition"))},
                         {"transition",
                          transition.is_null() ? Json(nullptr) : navigation_transition(transition)},
                         {"onRejected", Json::array()}});
    }
    result["exits"] = exits;
    const auto& lifecycle = data.at("lifecycle");
    result["lifecycle"] = {{"canEnter", condition(lifecycle.at("canEnter"))},
                           {"canLeave", condition(lifecycle.at("canLeave"))},
                           {"beforeEnter", Json::array()},
                           {"afterEnter", Json::array()},
                           {"beforeLeave", Json::array()},
                           {"afterLeave", Json::array()},
                           {"onEnterRejected", Json::array()},
                           {"onLeaveRejected", Json::array()}};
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
    return {
        {"displayName",
         label_text(project, messages, data.at("displayName"), path + "/displayName")},
        {"stackable", data.at("stackable")},
        {"stackLimit", optional(data, "stackLimit")},
        {"features", map_array(array(data, "features"),
                               [&](const Json& f) { return feature(project, messages, f, true); })},
        {"inventories", array(data, "inventories")},
        {"presentation", compiled_presentation}};
}

Json map_data(const Json& project, const NativeMessageProjection& messages, const std::string& id,
              const Json& data)
{
    const auto base = "/maps/" + escape(id) + "/data/";
    const auto& presentation = data.at("presentation");
    Json lowered_presentation{
        {"title",
         optional(presentation, "title").is_null()
             ? Json(nullptr)
             : text(project, messages, presentation.at("title"), base + "presentation/title")},
        {"background", reference(optional(presentation, "background"), "asset")},
        {"layout", reference(optional(presentation, "layout"), "layout")},
        {"initialMode", presentation.at("initialMode")}};
    std::map<std::string, std::string> location_ids;
    Json locations = Json::array(), connections = Json::array();
    for (const auto& loc : array(data, "locations")) {
        location_ids[object(loc.at("room"), "$ref").at("id").get<std::string>()] =
            loc.at("id").get<std::string>();
        Json item{{"id", loc.at("id")},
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
                  {"logicalOrder", loc.at("logicalOrder")}};
        locations.push_back(std::move(item));
    }
    for (const auto& connection : array(data, "connections")) {
        Json exits = Json::array();
        for (const auto& exit : array(connection, "exits"))
            exits.push_back({{"room", {{"kind", "room"}, {"id", exit.at("room")}}},
                             {"exitId", exit.at("exit")}});
        const auto& first = connection.at("exits").at(0);
        const auto source_room = first.at("room").get<std::string>();
        std::string target_room;
        const auto& room = object(object(project, "rooms"), source_room);
        for (const auto& exit : array(object(room, "data"), "exits"))
            if (exit.at("id") == first.at("exit")) {
                target_room = object(exit.at("target"), "$ref").at("id").get<std::string>();
                break;
            }
        const auto location_id = [&](const std::string& room_id) {
            auto it = location_ids.find(room_id);
            return it != location_ids.end() ? it->second : std::string{};
        };
        connections.push_back(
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
             {"hitRegions", array(connection, "hitRegions")}});
    }
    return {{"id", id},
            {"presentation", lowered_presentation},
            {"locations", locations},
            {"connections", connections}};
}

Json material_interfaces(const Json& project, Json* reactive_defaults = nullptr)
{
    // Publish custom uniform declarations used by spatial drivers and
    // ActiveText BBCode spans. Keep unrelated Materials' interfaces unchanged.
    std::map<std::string, std::set<std::string>> driven;
    const auto scan = [&](const auto& self, const Json& node) -> void {
        for (const auto& driver : node.value("reactiveDrivers", Json::array())) {
            if (string(driver, "property") != "materialParameter")
                continue;
            const auto parameter = string(driver, "parameter");
            const auto collect = [&](const Json& owner, const char* key) {
                if (!owner.contains(key))
                    return;
                const auto material = reference(owner.at(key).at("material"), "material");
                driven[material.at("id").get<std::string>()].insert(parameter);
            };
            collect(node, "materialApplication");
            collect(node, "flattenMaterialApplication");
            if (node.contains("mesh"))
                collect(node.at("mesh"), "materialApplication");
            if (node.contains("layoutSurface"))
                collect(node.at("layoutSurface"), "materialApplication");
        }
        for (const auto& child : node.value("children", Json::array()))
            self(self, child);
    };
    for (const auto* family : {"stages", "compositions"})
        for (const auto& [id, record] : object(project, family).items())
            for (const auto& node : record.at("data").at("nodes"))
                scan(scan, node);
    if (reactive_defaults && driven.empty())
        return Json::array();
    // Use the same generated registry shipped to the native shader compiler.
    // This is immutable build-time input, not an authored or on-disk registry.
    static const Json registry = Json::parse(authoring::material_registry_json);
    Json result = Json::array();
    for (const auto& [id, record] : object(project, "materials").items()) {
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
                for (const auto& candidate : registry.at("presets"))
                    if (candidate.at("id") == name) {
                        preset = &candidate;
                        break;
                    }
                break;
            }
            const auto target = object(base.at("material"), "$ref").at("id").get<std::string>();
            if (!seen.insert(target).second || !object(project, "materials").contains(target))
                break;
            data = &project.at("materials").at(target).at("data");
        }
        if (!preset)
            throw std::runtime_error("at /materials/" + id +
                                     "/data/base: Material runtime interface cannot resolve.");
        Json effective = Json::object();
        const auto& defaults = object(*preset, "defaultParameters");
        for (const auto& [name, param] : defaults.items())
            effective[name] = param;
        for (const auto& [name, binding] :
             object(preset->at("shader"), "standardUniforms").items()) {
            if (effective.contains(name))
                continue;
            for (const auto& role : registry.at("roles"))
                if (role.at("id") == preset->at("role"))
                    for (const auto& semantic : role.at("standardSemanticAvailability"))
                        if (semantic.at("semantic") == binding)
                            effective[name] = {{"type", semantic.at("logicalType")},
                                               {"binding", binding}};
        }
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
            for (const auto& [name, override] : object(**it, "parameters").items()) {
                Json merged = effective.value(name, Json::object());
                merged.update(override);
                effective[name] = std::move(merged);
            }
        Json parameters = Json::array();
        std::set<std::string> names;
        for (const auto& [name, value] : defaults.items())
            names.insert(name);
        for (const auto& [name, value] : object(preset->at("shader"), "standardUniforms").items())
            names.insert(name);
        if (preset->at("role") == "active-text" || preset->at("role") == "engine-3d")
            for (const auto& [name, value] : effective.items())
                names.insert(name);
        if (const auto found = driven.find(id); found != driven.end())
            names.insert(found->second.begin(), found->second.end());
        for (const auto& name : names)
            if (effective.contains(name) && effective.at(name).contains("type")) {
                const auto& param = effective.at(name);
                parameters.push_back({{"name", name},
                                      {"type", param.at("type")},
                                      {"rendererBinding", optional(param, "binding")}});
                if (reactive_defaults && driven.contains(id) && driven.at(id).contains(name) &&
                    param.at("type") == "float" && optional(param, "binding").is_null())
                    (*reactive_defaults)[id][name] =
                        param.contains("value") && param.at("value").is_number() ? param.at("value")
                                                                                 : Json(0.0);
            }
        Json interface{{"id", id}, {"role", preset->at("role")}, {"parameters", parameters}};
        if (preset->at("id") == "engine-3d-mtoon")
            interface["requiresModelVrm"] = true;
        auto shader_sources = preset->at("shader");
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
            for (const auto& [name, source] : object(**it, "shader").items()) {
                const char* field = name == "vertex"     ? "vertexSource"
                                    : name == "fragment" ? "fragmentSource"
                                                         : "varyingDefinition";
                const auto path = source.at("path").get<std::string>();
                shader_sources[field] = source.at("kind") == "project" ? "project:/" + path : path;
            }
        // A custom program's channel list is supplied by compiler reflection;
        // preset capabilities cannot prove which optional samplers it declares.
        if (preset->at("role") == "engine-3d" && shader_sources == preset->at("shader")) {
            interface["modelTextureChannels"] = Json::array();
            const auto& samplers = preset->at("capabilities").at("samplers");
            for (const auto channel : core::model_texture_channels) {
                const auto name = std::string(core::model_texture_channel_name(channel));
                if (samplers.value("s_" + name, "disabled") != "disabled")
                    interface["modelTextureChannels"].push_back(name);
            }
        }
        if (preset->at("role") == "transition" || preset->at("role") == "engine-3d") {
            Json textures = Json::object();
            for (auto it = chain.rbegin(); it != chain.rend(); ++it)
                for (const auto& [name, override] : object(**it, "textures").items()) {
                    Json merged = textures.value(name, Json::object());
                    merged.update(override);
                    textures[name] = std::move(merged);
                }
            std::set<std::string> texture_assets;
            for (const auto& [_, texture] : textures.items()) {
                const auto source = optional(texture, "source");
                if (source.is_null())
                    continue;
                if (source.contains("$ref")) {
                    texture_assets.insert(source.at("$ref").at("id").get<std::string>());
                    continue;
                }
                for (const auto& [asset_id, record] : object(project, "assets").items()) {
                    const auto& asset = record.at("data");
                    if (source.contains("uri") &&
                        source.at("uri") == "project:/" + string(object(asset, "source"), "path"))
                        texture_assets.insert(asset_id);
                    if (source.contains("alias"))
                        for (const auto& alias : asset.value("aliases", Json::array()))
                            if (alias == source.at("alias"))
                                texture_assets.insert(asset_id);
                }
            }
            interface["textureAssets"] = Json::array();
            for (const auto& asset : texture_assets)
                interface["textureAssets"].push_back({{"kind", "asset"}, {"id", asset}});
        }
        result.push_back(std::move(interface));
    }
    return result;
}

Json archetype_default_data(const std::string& kind)
{
    if (kind == "interactable")
        return {{"kind", "interactable"},
                {"displayName", "Interactable"},
                {"stackable", false},
                {"stackLimit", nullptr},
                {"presentation",
                 {{"visual", nullptr},
                  {"materialApplication", nullptr},
                  {"cursor", nullptr},
                  {"inputRegions", Json::array()}}},
                {"features", Json::array()},
                {"inventories", Json::array()}};
    if (kind == "character") {
        return {
            {"kind", "character"},
            {"displayName", "Character"},
            {"dialogue",
             {{"name", "Character"},
              {"nameColor", nullptr},
              {"textColor", nullptr},
              {"styleClass", ""}}},
            {"defaults",
             {{"profileId", "stage"},
              {"expressionId", "neutral"},
              {"appearanceId", nullptr},
              {"idleId", nullptr}}},
            {"profiles",
             Json::array(
                 {{{"id", "stage"},
                   {"label", "Stage"},
                   {"layers", Json::array({{{"id", "body"}, {"label", "Body"}, {"role", "body"}}})},
                   {"defaultPoseId", "default"},
                   {"animationClips", Json::array()},
                   {"automaticAnimations", {{"blink", nullptr}, {"speaking", nullptr}}},
                   {"poses",
                    Json::array({{{"id", "default"},
                                  {"label", "Default"},
                                  {"layers", Json::array({{{"layerId", "body"},
                                                           {"visual", nullptr},
                                                           {"materialApplication", nullptr},
                                                           {"offset", {{"x", 0}, {"y", 0}}},
                                                           {"scale", 1},
                                                           {"anchor", {{"x", 0.5}, {"y", 1}}},
                                                           {"visible", true}}})}}})}}})},
            {"expressions",
             Json::array({{{"id", "neutral"}, {"label", "Neutral"}, {"profiles", Json::array()}}})},
            {"appearances", Json::array()},
            {"gestures", Json::array()},
            {"idles", Json::array()},
            {"inventories", Json::array()}};
    }
    if (kind == "room")
        return {{"kind", "room"},
                {"stages",
                 Json::array(
                     {{{"inline",
                        {{"id", "default"}, {"space", "canvas-2d"}, {"nodes", Json::array()}}}}})},
                {"displayName", "Room"},
                {"description",
                 {{"markup", "active-text"}, {"source", {{"kind", "inline"}, {"text", ""}}}}},
                {"scriptHooks", Json::array()},
                {"exits", Json::array()},
                {"features", Json::array()},
                {"lifecycle",
                 {{"canEnter", {{"kind", "always"}}},
                  {"canLeave", {{"kind", "always"}}},
                  {"beforeEnter", Json::array()},
                  {"afterEnter", Json::array()},
                  {"beforeLeave", Json::array()},
                  {"afterLeave", Json::array()},
                  {"onEnterRejected", Json::array()},
                  {"onLeaveRejected", Json::array()}}}};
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
    Json configuration{{"traits", Json::array()},
                       {"defaultProperties", Json::array()},
                       {"data", archetype_default_data(kind)}};
    if (!optional(data, "base").is_null()) {
        const auto parent = object(data.at("base"), "$ref").at("id").get<std::string>();
        configuration = archetype_configuration(project, parent, active);
        if (string(configuration.at("data"), "kind") != kind)
            throw std::runtime_error("Archetype parent kind differs from child kind.");
    }
    for (const auto& [pointer, value] : object(data, "overrides").items()) {
        try {
            const auto path = Json::json_pointer(pointer);
            if (pointer != "/traits" && pointer != "/defaultProperties" && pointer != "/data" &&
                !pointer.starts_with("/traits/") && !pointer.starts_with("/defaultProperties/") &&
                !pointer.starts_with("/data/"))
                throw std::runtime_error("Disallowed override root.");
            configuration[path] = value;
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
    const auto id = object(archetype, "$ref").at("id").get<std::string>();
    std::set<std::string> active;
    Json configuration = archetype_configuration(project, id, active);
    const auto instance_kind = string(configuration.at("data"), "kind");
    if (instance_kind != kind)
        throw std::runtime_error("Instance Archetype kind mismatch.");
    for (const auto& [pointer, value] : object(record, "archetypeOverrides").items())
        configuration[Json::json_pointer(pointer)] = value;
    if (inherited_properties)
        *inherited_properties = configuration.at("defaultProperties");
    Json effective = record;
    effective["data"] = configuration.at("data");
    if (kind == "character")
        effective["data"]["initialWorldState"] = record.at("data").at("initialWorldState");
    Json traits = array(configuration, "traits");
    for (const auto& local : array(record, "traits"))
        if (std::find(traits.begin(), traits.end(), local) == traits.end())
            traits.push_back(local);
    effective["traits"] = std::move(traits);
    if (kind == "interactable") {
        Json defaults = configuration.at("defaultProperties");
        for (const auto& local : array(record, "defaultProperties")) {
            auto it = std::find_if(defaults.begin(), defaults.end(),
                                   [&](const Json& p) { return p.at("id") == local.at("id"); });
            if (it != defaults.end())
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
    Json identity{
        {"traits", sorted_strings(array(configuration, "traits"))},
        {"propertyAssignments", Json::array()},
        {"properties", map_array(array(configuration, "defaultProperties"), [&](const Json& prop) {
             return owner_contract(project, messages, prop, true);
         })}};
    for (const auto& prop : array(configuration, "defaultProperties"))
        if (prop.contains("defaultValue"))
            identity["propertyAssignments"].push_back(
                {{"propertyId", prop.at("id")},
                 {"value", property_value(project, messages, prop.at("defaultValue"))}});
    const std::string path = "/archetypes/" + escape(id) + "/configuration";
    Json lowered;
    if (kind == "room")
        lowered = room_data(project, messages, path, configuration.at("data"));
    else if (kind == "character")
        lowered = character_data(project, messages, path, configuration.at("data"), true);
    else
        lowered = interactable_data(project, messages, path, configuration.at("data"));
    lowered.update(identity);
    return {{"id", id}, {"instanceKind", kind}, {"configuration", lowered}};
}

Json property_contracts(const Json& project, const NativeMessageProjection& messages,
                        const Json& inherited, const Json& local)
{
    Json result = Json::array();
    std::map<std::string, Json> inherited_by_id;
    std::set<std::string> local_ids;
    for (const auto& p : inherited)
        inherited_by_id[string(p, "id")] = p;
    for (const auto& p : local)
        local_ids.insert(string(p, "id"));
    for (const auto& p : inherited)
        if (!local_ids.contains(string(p, "id")))
            result.push_back(owner_contract(project, messages, p, true));
    for (const auto& p : local) {
        auto found = inherited_by_id.find(string(p, "id"));
        Json merged = found == inherited_by_id.end() ? p : found->second;
        merged.update(p);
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
    for (const auto& trait_id : trait_ids) {
        const auto& trait = object(object(project, "traits"), trait_id.get<std::string>());
        const auto& kinds = array(trait, "ownerKinds");
        if (std::find(kinds.begin(), kinds.end(), Json(owner_kind)) == kinds.end())
            continue;
        for (const auto& property : array(trait, "properties")) {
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
            project, object(archetype, "$ref").at("id").get<std::string>(), active);
        for (const auto& prop : array(inherited, "defaultProperties")) {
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
    for (const auto& prop : array(record, "defaultProperties")) {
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
    const auto definition_id =
        object(instance.at("definition"), "$ref").at("id").get<std::string>();
    const auto& record = object(object(project, "interactables"), definition_id);
    Json traits = array(effective_record(project, "interactable", record), "traits");
    for (const auto& remove : array(instance.at("traits"), "remove"))
        traits.erase(std::remove(traits.begin(), traits.end(), remove), traits.end());
    for (const auto& add : array(instance.at("traits"), "add"))
        if (std::find(traits.begin(), traits.end(), add) == traits.end())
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
    for (const auto& local : array(instance, "localProperties")) {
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
    Json result{{"id", id},
                {"definition", reference(instance.at("definition"), "interactable-definition")},
                {"location", location(instance.at("location"))},
                {"enabled", instance.at("enabled")},
                {"visible", instance.at("visible")},
                {"quantity", instance.at("quantity")},
                {"traitAdds", sorted_strings(array(instance.at("traits"), "add"))},
                {"traitRemoves", sorted_strings(array(instance.at("traits"), "remove"))}};
    Json property_overrides = Json::array(), local = Json::array();
    const auto definition_id =
        object(instance.at("definition"), "$ref").at("id").get<std::string>();
    const auto it = definition_properties.find(definition_id);
    const auto effective = effective_instance_properties(
        project, instance, it != definition_properties.end() ? it->second : EffectiveProperties{});
    std::set<std::string> defined;
    for (const auto& property : effective)
        if (property.source != "local")
            defined.insert(property.id);
    for (const auto& prop : array(instance, "localProperties")) {
        const auto property_id = string(prop, "id");
        if (defined.contains(property_id))
            property_overrides.push_back(
                {{"propertyId", prop.at("id")},
                 {"value", property_value(project, messages, prop.at("value"))}});
        else {
            Json contract = owner_contract(project, messages, prop, false);
            contract["value"] = property_value(project, messages, prop.at("value"));
            local.push_back(std::move(contract));
        }
    }
    std::sort(
        property_overrides.begin(), property_overrides.end(), [](const Json& a, const Json& b) {
            return a.at("propertyId").get<std::string>() < b.at("propertyId").get<std::string>();
        });
    result["propertyOverrides"] = property_overrides;
    result["localProperties"] = local;
    const auto& material = instance.at("materialApplication");
    if (!optional(material, "material").is_null())
        result["materialOverride"] = reference(material.at("material"), "material");
    result.update(material_overrides(material));
    Json features = Json::array();
    for (const auto& override : array(instance, "featureOverrides")) {
        Json properties = Json::array();
        for (const auto& prop : array(override, "properties"))
            properties.push_back({{"propertyId", prop.at("propertyId")},
                                  {"value", property_value(project, messages, prop.at("value"))}});
        std::sort(properties.begin(), properties.end(), [](const Json& a, const Json& b) {
            return a.at("propertyId").get<std::string>() < b.at("propertyId").get<std::string>();
        });
        features.push_back(
            {{"featureId", override.at("featureId")},
             {"traitAdds", sorted_strings(array(override.at("traits"), "add"))},
             {"traitRemoves", sorted_strings(array(override.at("traits"), "remove"))},
             {"propertyOverrides", properties}});
    }
    result["featureOverrides"] = features;
    return result;
}
} // namespace

Json lower_focused_character_definition(const Json& admitted_project,
                                        const NativeMessageProjection& messages,
                                        const std::string& id)
{
    const auto& project = messages.lowered_project;
    const auto& record = project.at("characters").at(id);
    const Json effective = effective_record(project, "character", record);
    Json item{{"id", id},
              {"traits", Json::array()},
              {"propertyAssignments", Json::array()},
              {"properties", Json::array()}};
    item.update(character_data(admitted_project, messages, "/characters/" + escape(id) + "/data",
                               effective.at("data"), false, true));
    return item;
}

Json lower_shared_authoring_project(const Json& admitted_project,
                                    const NativeMessageProjection& messages)
{
    const Json& project = messages.lowered_project;
    Json definitions{{"characters", Json::array()},    {"rooms", Json::array()},
                     {"interactables", Json::array()}, {"verbs", Json::array()},
                     {"interactions", Json::array()},  {"scenes", Json::array()},
                     {"dialogues", Json::array()},     {"maps", Json::array()}};
    std::map<std::string, EffectiveProperties> definition_properties;
    for (const auto& [id, record] : object(project, "characters").items()) {
        Json inherited;
        const Json effective = effective_record(project, "character", record, &inherited);
        Json item = property_base(project, messages, id, effective);
        item["properties"] =
            property_contracts(project, messages, inherited, array(record, "localProperties"));
        item.update(character_data(admitted_project, messages,
                                   "/characters/" + escape(id) + "/data", effective.at("data"),
                                   false));
        definitions["characters"].push_back(std::move(item));
    }
    for (const auto& [id, record] : object(project, "rooms").items()) {
        Json inherited;
        const Json effective = effective_record(project, "room", record, &inherited);
        Json item = property_base(project, messages, id, effective);
        item["properties"] =
            property_contracts(project, messages, inherited, array(record, "localProperties"));
        item.update(room_data(admitted_project, messages, "/rooms/" + escape(id) + "/data",
                              effective.at("data")));
        definitions["rooms"].push_back(std::move(item));
    }
    for (const auto& [id, record] : object(project, "interactables").items()) {
        const auto effective = effective_record(project, "interactable", record);
        Json item{{"id", id},
                  {"traits", sorted_strings(array(effective, "traits"))},
                  {"propertyAssignments", Json::array()}};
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
        item.update(interactable_data(admitted_project, messages,
                                      "/interactables/" + escape(id) + "/data",
                                      effective.at("data")));
        definitions["interactables"].push_back(std::move(item));
    }
    for (const auto& [id, record] : object(project, "verbs").items())
        definitions["verbs"].push_back(verb(admitted_project, messages, id, record.at("data")));
    for (const auto& [id, record] : object(project, "interactions").items())
        definitions["interactions"].push_back({{"id", id}});
    for (const auto& [id, record] : object(project, "scenes").items())
        definitions["scenes"].push_back(scene(admitted_project, messages, id, record.at("data")));
    for (const auto& [id, record] : object(project, "dialogues").items())
        definitions["dialogues"].push_back(
            dialogue(admitted_project, messages, id, record.at("data")));
    for (const auto& [id, record] : object(project, "maps").items())
        definitions["maps"].push_back(map_data(admitted_project, messages, id, record.at("data")));

    Json compiled_properties = properties(admitted_project, messages);
    Json instances = Json::array();
    for (const auto& [id, value] : object(project, "interactableInstances").items()) {
        Json lowered =
            compiled_instance(admitted_project, messages, id, value, definition_properties);
        const auto definition_id =
            object(value.at("definition"), "$ref").at("id").get<std::string>();
        for (const auto& prop : effective_instance_properties(
                 project, value, definition_properties.at(definition_id))) {
            Json identity = owner_contract(admitted_project, messages, prop.contract, false);
            identity["owner"] = {{"kind", "interactable"},
                                 {"interactable", {{"kind", "interactable"}, {"id", id}}}};
            identity["scope"] = "identity";
            compiled_properties.push_back(std::move(identity));
        }
        instances.push_back(std::move(lowered));
    }
    for (const auto& property : lower_authoring_global_properties(admitted_project, messages))
        compiled_properties.push_back(property);
    Json compiled_archetypes = Json::array();
    for (const auto& [id, record] : object(project, "archetypes").items())
        compiled_archetypes.push_back(archetype_definition(admitted_project, messages, id, record));

    bool project_inventory = false, player_operand = false;
    const std::function<void(const Json&)> scan = [&](const Json& value) {
        if (value.is_array()) {
            for (const auto& item : value)
                scan(item);
        } else if (value.is_object()) {
            if (value.value("kind", Json(nullptr)) == "player-inventory") {
                project_inventory = true;
                player_operand = true;
            }
            // Authored project-owned references are normalized to the
            // canonical player Inventory by inventory(), regardless of the
            // authored inventoryId spelling.
            if (!optional(value, "inventoryId").is_null() &&
                string(object(value, "owner"), "kind") == "project")
                project_inventory = true;
            for (const auto& [key, item] : value.items())
                scan(item);
        }
    };
    scan(project);
    Json compiled_settings = settings(admitted_project, messages);
    if (player_operand)
        compiled_settings["inventory"]["playerInventory"] = "player";
    Json result{{"project", project.at("project")},
                {"settings", compiled_settings},
                {"properties", compiled_properties},
                {"traits", traits(admitted_project, messages)},
                {"archetypes", compiled_archetypes},
                {"inventories", project_inventory ? Json::array({{{"id", "player"},
                                                                  {"label", "Player Inventory"}}})
                                                  : Json::array()},
                {"interactableInstances", instances},
                {"definitions", definitions},
                {"resources",
                 {{"layouts", layouts(admitted_project, messages)},
                  {"materialInterfaces", material_interfaces(project)}}}};
    if (project.contains("profiles"))
        result["profiles"] = project.at("profiles");
    if (project.contains("inputActions"))
        result["inputActions"] = project.at("inputActions");
    if (project.contains("unlocks")) {
        Json unlocks = Json::object();
        for (const auto& [id, definition] : project.at("unlocks").items()) {
            Json entry{{"kind", definition.at("kind")}};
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
        for (const auto& [id, shape] : project.at("profileProperties").items())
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
        return value.is_boolean() || value.is_number() || value.is_string()
                   ? Json{{"kind", "value"}, {"value", value}}
                   : Json{{"kind", "missing"}};
    };
    const auto missing = Json{{"kind", "missing"}};
    if (collection == "interactables" && object(project, "interactableInstances").contains(id)) {
        const auto& instance = project.at("interactableInstances").at(id);
        const auto definition_id = instance.at("definition").at("$ref").at("id").get<std::string>();
        auto properties = effective_instance_properties(
            project, instance, effective_definition_properties(project, definition_id));
        const auto* property = property_by_id(properties, property_id);
        if (!property)
            return missing;
        for (const auto& local : array(instance, "localProperties"))
            if (local.at("id") == property_id && !local.at("value").is_null())
                return scalar(local.at("value"));
        return property->has_default ? scalar(property->default_value) : missing;
    }
    if (!object(project, collection).contains(id))
        return missing;
    auto record = project.at(collection).at(id);
    if (collection == "rooms" || collection == "characters" || collection == "interactables")
        record = effective_focused_authoring_record(project, collection, id);
    for (const auto& local : array(record, "localProperties"))
        if (local.at("id") == property_id)
            return scalar(local.at("value"));
    for (const auto& trait_id : array(record, "traits"))
        for (const auto& property :
             array(object(object(project, "traits"), trait_id.get<std::string>()), "properties"))
            if (property.at("id") == property_id && property.contains("defaultValue"))
                return scalar(property.at("defaultValue"));
    return missing;
}

Json lower_focused_controller_queries(const Json& project)
{
    Json queries{{"variables", Json::array()},
                 {"definitions", Json::array()},
                 {"properties", Json::array()},
                 {"interactableLocations", Json::array()},
                 {"characterLocations", Json::array()}};
    for (const auto& [id, record] : object(project, "variables").items()) {
        const auto& data = record.at("data");
        if (data.at("type") != "message")
            queries["variables"].push_back(
                {{"id", id}, {"type", data.at("type")}, {"value", data.at("value")}});
    }
    const auto append_properties = [&](const std::string& kind, const std::string& id,
                                       const auto& values) {
        for (const auto& [property, value] : values) {
            Json result{{"kind", "missing"}};
            if (value && (value->is_null() || value->is_boolean() || value->is_number() ||
                          value->is_string()))
                result = {{"kind", "value"}, {"value", *value}};
            queries["properties"].push_back({{"ownerKind", kind},
                                             {"ownerId", id},
                                             {"propertyId", property},
                                             {"result", std::move(result)}});
        }
    };
    for (const auto* family : {"rooms", "characters", "interactables", "scenes", "dialogues",
                               "verbs", "interactions", "maps"}) {
        for (const auto& [id, record] : object(project, family).items()) {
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
                        for (const auto& property : inherited)
                            if (property.contains("defaultValue"))
                                values[string(property, "id")] = property.at("defaultValue");
                            else
                                values.try_emplace(string(property, "id"), std::nullopt);
                        for (const auto& property : array(record, "localProperties"))
                            if (property.contains("value"))
                                values[string(property, "id")] = property.at("value");
                            else
                                values.try_emplace(string(property, "id"), std::nullopt);
                        append_properties(kind, id, values);
                    }
                    if (kind == "character")
                        queries["characterLocations"].push_back(
                            {{"characterId", id},
                             {"location",
                              location(
                                  effective.at("data").at("initialWorldState").at("location"))}});
                } catch (const std::exception&) {
                    // Unresolvable query-only configuration does not admit
                    // entity state or invalidate an unrelated focused Stage.
                    continue;
                }
            }
            queries["definitions"].push_back(
                {{"collection", collection},
                 {"id", id},
                 {"displayName", name.is_string() ? name : Json(nullptr)}});
        }
    }
    for (const auto& [id, instance] : object(project, "interactableInstances").items()) {
        try {
            const auto definition =
                object(instance.at("definition"), "$ref").at("id").get<std::string>();
            if (!object(project, "interactables").contains(definition))
                continue;
            const auto properties = effective_instance_properties(
                project, instance, effective_definition_properties(project, definition));
            std::map<std::string, std::optional<Json>> values;
            for (const auto& property : properties)
                values[property.id] =
                    property.has_default ? std::optional{property.default_value} : std::nullopt;
            for (const auto& property : array(instance, "localProperties"))
                if (property.contains("value"))
                    values[string(property, "id")] = property.at("value");
            append_properties("interactable", id, values);
            queries["interactableLocations"].push_back(
                {{"interactableId", id}, {"location", location(instance.at("location"))}});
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

Json lower_typography(const Json& typography)
{
    Json result = typography;
    for (auto& family : result["fontFamilies"]) {
        for (const auto* field : {"regular", "bold", "italic", "boldItalic"})
            if (family.contains(field))
                family[field] = reference(family.at(field), "asset");
    }
    for (auto& style : result["styles"]) {
        if (!style.contains("material"))
            continue;
        const auto lowered = material_application(style.at("material"));
        style["material"] = {{"material", lowered.at("material")},
                             {"parameters", lowered.value("materialParameters", Json::array())},
                             {"textures", lowered.value("materialTextures", Json::array())}};
    }
    return result;
}

core::ModelBinding decode_authoring_model_binding(const Json& value)
{
    using namespace core;
    const auto selector = [](const Json& raw) {
        ModelNameSelector result{raw.at("name").get<std::string>(), {}};
        if (raw.contains("occurrence"))
            result.occurrence = raw.at("occurrence").get<std::uint32_t>();
        return result;
    };
    ModelBinding result;
    result.key = value.at("bindingKey").get<std::string>();
    if (value.contains("sourceRevision"))
        result.source_revision = value.at("sourceRevision").get<std::string>();
    if (value.at("kind") == "node") {
        ModelNodeSelector node{selector(value.at("scene")), {}};
        for (const auto& part : value.at("path"))
            node.path.push_back(selector(part));
        result.selector = std::move(node);
    } else if (value.at("kind") == "clip") {
        result.selector = ModelClipSelector{selector(value.at("clip"))};
    } else if (value.at("kind") == "morph") {
        const auto& raw = value.at("target");
        ModelMorphSelector morph{raw.value("name", "")};
        if (raw.contains("mesh"))
            morph.mesh = raw.at("mesh").get<std::uint32_t>();
        if (raw.contains("node"))
            morph.node = raw.at("node").get<std::uint32_t>();
        if (raw.contains("ordinal"))
            morph.ordinal = raw.at("ordinal").get<std::uint32_t>();
        result.selector = std::move(morph);
    } else {
        result.selector = ModelMaterialSelector{selector(value.at("sourceMaterial"))};
    }
    return result;
}

authoring::ModelPreparation prepare_pinned_model_asset(const Json& data,
                                                       const std::filesystem::path& root,
                                                       const Json& revisions,
                                                       const std::string& owner_path)
{
    namespace fs = std::filesystem;
    using namespace core;
    using namespace authoring;
    const auto fail = [&](std::string code, std::string message) -> void {
        throw NativeCompileDiagnostic(owner_path, std::move(code), std::move(message));
    };
    const auto relative = data.at("source").at("path").get<std::string>();
    const auto source_path = fs::path(std::u8string(relative.begin(), relative.end()));
    const auto matches = [&](const std::string& name, std::string_view bytes) {
        return revisions.contains(name) && revisions.at(name).is_string() &&
               source_revision_matches(bytes, revisions.at(name).get<std::string>());
    };
    if (!revisions.contains(relative))
        fail("model.source_revision", "Model source is not pinned: " + relative);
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
    const auto declared = data.value("modelDependencies", std::vector<std::string>{});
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
    return std::move(prepared).value();
}

// Stage and Composition nodes already participate in both sc2 projections.
// Hash resolved structure once per Asset, excluding geometry and image bytes.
static std::string model_structure_hash(const authoring::ModelPreparation& prepared,
                                        const Json& bindings)
{
    Json structure{{"bindings", bindings},
                   {"defaultScene", prepared.model.default_scene.value_or(UINT32_MAX)}};
    for (const auto& scene : prepared.model.scenes)
        structure["scenes"].push_back(Json::array({scene.name, scene.roots}));
    for (const auto& node : prepared.model.nodes) {
        auto entry = Json::array({node.name, node.local, node.children});
        if (node.rest_trs) {
            const auto& rest = *node.rest_trs;
            entry.push_back(
                Json::array({rest.position.x, rest.position.y, rest.position.z, rest.rotation.x,
                             rest.rotation.y, rest.rotation.z, rest.rotation.w, rest.scale.x,
                             rest.scale.y, rest.scale.z}));
        }
        if (node.skin || (node.mesh && !prepared.model.meshes[*node.mesh].morph_targets.empty()))
            entry.push_back(Json{{"mesh", node.mesh.value_or(UINT32_MAX)},
                                 {"skin", node.skin.value_or(UINT32_MAX)},
                                 {"weights", node.morph_weights}});
        structure["nodes"].push_back(std::move(entry));
    }
    for (std::uint32_t mesh = 0; mesh < prepared.model.meshes.size(); ++mesh)
        for (const auto& target : prepared.model.meshes[mesh].morph_targets)
            structure["morphTargets"].push_back(
                Json::array({mesh, target.name, target.default_weight}));
    for (const auto& skin : prepared.model.skins) {
        Json joints = Json::array();
        for (const auto& joint : skin.joints)
            joints.push_back(Json::array({joint.node, joint.inverse_bind}));
        structure["skins"].push_back(Json::array({skin.name, std::move(joints)}));
    }
    for (const auto& clip : prepared.clips) {
        Json channels = Json::array();
        for (const auto& channel : clip.channels)
            channels.push_back(
                Json::array({channel.node, channel.path, channel.interpolation,
                             core::sha256_hex(std::as_bytes(std::span(channel.times))),
                             core::sha256_hex(std::as_bytes(std::span(channel.values)))}));
        auto entry = Json::array({clip.name, clip.duration, channels});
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
    const auto canonical = structure.dump();
    return core::sha256_hex(std::as_bytes(std::span(canonical)));
}

ModelAttachmentLowerer
pinned_model_attachment_lowerer(const Json& project, const std::filesystem::path& root,
                                const Json& revisions,
                                std::optional<std::pair<std::string, std::uint32_t>> preview_scene)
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
    for (const auto& [id, record] : object(project, "assets").items()) {
        const auto& data = object(record, "data");
        if (data.value("kind", "") != "model")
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
                for (const auto& child : value)
                    self(self, child);
            } else if (value.is_object()) {
                if (value.contains("clipAsset"))
                    add_reference(value.at("clipAsset"));
                for (const auto& model : array(object(value, "dependencies"), "models"))
                    add_reference(model);
                for (const auto& target : array(object(value, "additionalDependencies"), "targets"))
                    if (target.value("kind", "") == "record" &&
                        target.value("collection", "") == "assets")
                        declared.insert(string(target, "id"));
                for (const auto& [key, child] : value.items()) {
                    (void)key;
                    self(self, child);
                }
            }
        };
        for (const auto* collection :
             {"stages", "compositions", "scenes", "dialogues", "rooms", "characters", "archetypes",
              "interactables", "interactions", "verbs", "scripts", "layouts"})
            visit(visit, object(project, collection));
        std::erase_if(vrma_assets, [&](const auto& id) { return !declared.contains(id); });
    }
    return [&project, root, &revisions, preview_scene, vrma_assets = std::move(vrma_assets),
            cache = std::map<std::string, PreparedAsset>{},
            animation_cache = std::map<std::string, ModelPreparation>{}](
               const Json& authored, const std::string& path) mutable -> Json {
        const auto fail = [&](std::string code, std::string message) -> void {
            throw NativeCompileDiagnostic(path, std::move(code), std::move(message));
        };
        const auto asset = reference(authored.at("asset"), "asset");
        const auto id = asset.at("id").get<std::string>();
        const auto& assets = object(project, "assets");
        const auto require_image = [&](const Json& ref) {
            const auto image = reference(ref, "asset");
            const auto image_id = image.at("id").get<std::string>();
            if (!assets.contains(image_id) || assets.at(image_id).at("data").at("kind") != "image")
                fail("model.texture_asset_kind", "Model texture must reference an Image Asset.");
            return image;
        };
        if (!assets.contains(id) || assets.at(id).at("data").at("kind") != "model")
            fail("model.asset_kind", "Model must reference a Model Asset.");
        auto found = cache.find(id);
        if (found == cache.end()) {
            const auto& data = assets.at(id).at("data");
            PreparedAsset record{
                prepare_pinned_model_asset(data, root, revisions, path), {}, {}, {}};
            std::set<std::string> keys;
            for (const auto& raw : array(data, "modelBindings")) {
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
                for (const auto& [name, image] : object(raw, "textureOverrides").items()) {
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
        if (authored.value("_modelCapabilities", false)) {
            if (!prepared_model_requires_vrm(record.prepared.model))
                return nullptr;
            return Json{
                {"animationOnly", record.prepared.model.animation_only},
                {"hasBoneTracks", std::ranges::any_of(record.prepared.clips, [](const auto& clip) {
                     return !clip.channels.empty();
                 })}};
        }
        const auto lower_occurrence = [&](const Json& authored,
                                          std::optional<std::uint32_t> forced_scene) -> Json {
            ModelOccurrenceSelectors selectors;
            if (authored.contains("scene"))
                selectors.scene = authored.at("scene").get<std::string>();
            if (authored.contains("sceneOrdinal")) {
                const auto& ordinal = authored.at("sceneOrdinal");
                selectors.scene_ordinal =
                    ModelSceneOrdinal{ordinal.at("index").get<std::uint32_t>(),
                                      ordinal.at("sourceRevision").get<std::string>()};
            }
            if (authored.contains("roots"))
                selectors.roots = authored.at("roots").get<std::vector<std::string>>();
            if (authored.value("rootTransformMode", "model-owned") == "stage-owned")
                selectors.root_transform_mode = ModelRootTransformMode::StageOwned;
            selectors.excluded_clips = authored.value("excludedClips", std::vector<std::string>{});
            std::vector<AuthoredModelNodeOverride> overrides;
            const auto vec = [](const Json& value) -> Vec3 {
                return {value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
            };
            for (const auto& [key, value] : object(authored, "nodeOverrides").items()) {
                selectors.node_overrides.push_back(key);
                TransformOverride transform;
                if (value.contains("position"))
                    transform.position = vec(value.at("position"));
                if (value.contains("rotationDeg"))
                    transform.rotation = euler_yxz_degrees(vec(value.at("rotationDeg")));
                if (value.contains("scale"))
                    transform.scale = vec(value.at("scale"));
                overrides.push_back({key, transform, value.value("mode", "replace") == "additive"});
            }
            for (const auto& [key, value] : object(authored, "materialOverrides").items()) {
                (void)value;
                selectors.texture_overrides.push_back(key);
            }
            for (const auto& [key, value] : object(authored, "textureOverrides").items()) {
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
            Json result{{"asset", asset},
                        {"scene", occurrence.scene},
                        {"ozzClipCount", record.prepared.clips.size()},
                        {"activeNodeCount", resolved.value().subtrees.nodes.size()},
                        {"structureHash", record.structure_hash}};
            if (occurrence.roots)
                result["roots"] = *occurrence.roots;
            if (occurrence.stage_owned_root)
                result["rootTransformMode"] = "stage-owned";
            if (!resolved.value().excluded_clips.empty())
                result["excludedClips"] = resolved.value().excluded_clips;
            for (const auto& entry : occurrence.local_overrides) {
                if (!result.contains("nodeOverrides"))
                    result["nodeOverrides"] = Json::array();
                Json wire{{"node", entry.node}};
                const auto& transform = entry.transform;
                if (transform.position)
                    wire["position"] = {transform.position->x, transform.position->y,
                                        transform.position->z};
                if (transform.rotation)
                    wire["rotation"] = {transform.rotation->x, transform.rotation->y,
                                        transform.rotation->z, transform.rotation->w};
                if (transform.scale)
                    wire["scale"] = {transform.scale->x, transform.scale->y, transform.scale->z};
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
                    slots[slot] = {{"slot", slot},
                                   {"materialApplication",
                                    {{"material", material},
                                     {"parameters", Json::array()},
                                     {"textures", Json::array()}}}};
            for (std::size_t i = 0; i < selectors.texture_overrides.size(); ++i) {
                const auto slot = resolved.value().texture_overrides[i];
                const auto& key = selectors.texture_overrides[i];
                const auto source =
                    object(authored, "materialOverrides").value(key, Json::object());
                auto entry = slots.contains(slot) ? slots.at(slot) : Json{{"slot", slot}};
                const auto effective_material =
                    source.contains("material")       ? reference(source.at("material"), "material")
                    : record.materials.contains(slot) ? record.materials.at(slot)
                                                      : Json(nullptr);
                if (!effective_material.is_null()) {
                    auto overrides = material_overrides(source);
                    // Standard Engine3D samplers use the same typed texture requests as
                    // glTF channels. Occurrence channel shorthand is applied afterward.
                    auto named_textures = overrides.value("materialTextures", Json::array());
                    auto custom_textures = Json::array();
                    for (const auto& texture : named_textures) {
                        const auto name = texture.at("name").get<std::string>();
                        const auto channel =
                            name.starts_with("s_")
                                ? parse_model_texture_channel(std::string_view(name).substr(2))
                                : std::nullopt;
                        if (channel)
                            images.insert_or_assign(ModelTextureKey{slot, *channel},
                                                    texture.at("source"));
                        else
                            custom_textures.push_back(texture);
                    }
                    overrides["materialTextures"] = std::move(custom_textures);
                    entry["materialApplication"] = {
                        {"material", effective_material},
                        {"parameters", overrides.value("materialParameters", Json::array())},
                        {"textures", overrides.value("materialTextures", Json::array())}};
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
                channels.update(object(authored, "textureOverrides").value(key, Json::object()));
                for (const auto& [name, image] : channels.items()) {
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
            if (authored.value("castShadows", false) && !selected_materials.empty() &&
                std::ranges::all_of(selected_materials, [&](const std::uint32_t slot) {
                    const auto entry = slots.find(slot);
                    if (entry != slots.end()) {
                        if (entry->second.contains("alphaMode"))
                            return entry->second.at("alphaMode") == "blend";
                        if (entry->second.contains("materialApplication")) {
                            const auto& materials = object(project, "materials");
                            auto id = entry->second.at("materialApplication")
                                          .at("material")
                                          .at("id")
                                          .get<std::string>();
                            for (std::size_t depth = 0;
                                 depth < materials.size() && materials.contains(id); ++depth) {
                                const auto& data = materials.at(id).at("data");
                                if (data.contains("alphaMode"))
                                    return data.at("alphaMode") == "blend";
                                const auto& base = data.at("base");
                                if (base.at("kind") != "material")
                                    break;
                                id = base.at("material").at("$ref").at("id").get<std::string>();
                            }
                        }
                    }
                    return record.prepared.model.materials[slot].alpha_mode ==
                           ModelAlphaMode::Blend;
                }))
                fail("spatial.blend_model_shadow_ignored",
                     "Explicit castShadows requires at least one non-blend Model surface.");
            for (auto& [slot, entry] : slots) {
                (void)slot;
                result["materialOverrides"].push_back(std::move(entry));
            }
            if (images.size() > model_limits::texture_slots)
                fail("model.budget_exceeded", "Model texture override budget exceeded.");
            for (const auto& [slot, image] : images) {
                if (!result.contains("textures"))
                    result["textures"] = Json::array();
                result["textures"].push_back({{"slot", slot.material},
                                              {"channel", model_texture_channel_name(slot.channel)},
                                              {"image", image}});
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
                        channels.push_back({{"node", ch.node}, {"property", prop_name}});
                    }
                    Json morph_channels = Json::array();
                    for (const auto& track : clip.morph_tracks) {
                        def.morph_channels.insert({track.node, track.target});
                        morph_channels.push_back({{"node", track.node}, {"target", track.target}});
                    }
                    Json wire_clip{{"duration", clip.duration}, {"channels", channels}};
                    if (!morph_channels.empty())
                        wire_clip["morphChannels"] = std::move(morph_channels);
                    catalog_clips.push_back(std::move(wire_clip));
                    catalog.clips.push_back(std::move(def));
                }
                result["playbackCatalog"] = {{"nodeCount", node_count},
                                             {"writableNodes", writable_nodes},
                                             {"clips", std::move(catalog_clips)}};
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
                        channels.push_back({{"node", channel.node}, {"target", channel.target}});
                    }
                    morph_keys[name] = std::move(channels);
                }
                if (!catalog.morph_channels.empty()) {
                    Json channels = Json::array();
                    for (const auto channel : catalog.morph_channels)
                        channels.push_back({{"node", channel.node}, {"target", channel.target}});
                    result["playbackCatalog"]["morphChannels"] = std::move(channels);
                }
                if (!morph_keys.empty())
                    result["playbackCatalog"]["morphKeys"] = std::move(morph_keys);
                const auto resolve_writable_node = [&](const std::string& name) -> std::uint32_t {
                    const auto found = node_keys.find(name);
                    if (found == node_keys.end())
                        fail("model.node_unavailable",
                             "Unknown or ambiguous Model Node '" + name + "'.");
                    const auto index = found->get<std::uint32_t>();
                    if (index >= catalog.writable.size() || !catalog.writable[index])
                        fail("model.locked_node", "Model Node '" + name + "' is not writable.");
                    return index;
                };
                std::map<std::uint32_t, bool> visibility;
                for (const auto& [name, visible] : object(authored, "nodeVisibility").items())
                    if (!visibility.emplace(resolve_writable_node(name), visible.get<bool>())
                             .second)
                        fail("model.node_visibility_conflict",
                             "Duplicate resolved Model visibility node.");
                for (const auto& [index, visible] : visibility) {
                    if (!result.contains("nodeVisibility"))
                        result["nodeVisibility"] = Json::array();
                    result["nodeVisibility"].push_back({{"node", index}, {"visible", visible}});
                }
                // The prepared morph binding catalogue is supplied by #809.
                // Validate against it rather than silently dropping authored weights.
                ModelPlayback morph_probe;
                for (const auto& [key, weight] : object(authored, "morphWeights").items()) {
                    const auto value = weight.get<double>();
                    if (!morph_probe.set_morph_weight(catalog, key, value))
                        fail("model.morph_unavailable",
                             "Unknown or invalid Model morph override '" + key + "'.");
                    result["morphWeights"][key] = value;
                }
                // Humanoid intent is backend-neutral. Resolve explicit Model
                // Node selectors here; the compiled decoder checks bounds,
                // uniqueness and ancestry before the occurrence is admitted.
                ModelPlayback expression_probe;
                for (const auto& [key, weight] : object(authored, "expressionWeights").items()) {
                    const auto value = weight.get<double>();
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
                    for (auto& [name, selector] : binding.items())
                        selector = resolve_writable_node(selector.get<std::string>());
                    result["gazeBinding"] = std::move(binding);
                }
                for (auto chain : array(authored, "ik")) {
                    auto& binding = chain.at("binding");
                    if (!binding.contains("limb"))
                        for (const auto* field : {"start", "mid", "end"})
                            binding[field] =
                                resolve_writable_node(binding.at(field).get<std::string>());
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
                                    .emplace(external_id, prepare_pinned_model_asset(
                                                              assets.at(external_id).at("data"),
                                                              root, revisions, path))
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
                            channels.push_back(
                                {{"node", channel.node},
                                 {"property", channel.property == ModelProperty::Rotation
                                                  ? "rotation"
                                                  : "translation"}});
                        Json item{{"duration", definition.duration},
                                  {"channels", std::move(channels)}};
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
                    for (const auto& raw_clip : array(authored, "clips")) {
                        const auto selector = raw_clip.at("clip").get<std::string>();
                        ModelClipRequest req{0};
                        if (raw_clip.contains("clipAsset")) {
                            const auto ref = reference(raw_clip.at("clipAsset"), "asset");
                            const auto external_id = ref.at("id").get<std::string>();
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
                        const auto loop_str = raw_clip.value("loopMode", std::string("once"));
                        req.loop = loop_str == "loop"        ? MotionTrackLoop::Loop
                                   : loop_str == "ping-pong" ? MotionTrackLoop::PingPong
                                                             : MotionTrackLoop::Once;
                        const auto clock_str = raw_clip.value("clock", std::string("gameplay"));
                        req.clock =
                            clock_str == "ambient" ? ModelClock::Ambient : ModelClock::Gameplay;
                        req.rate = raw_clip.value("rate", 1.0);
                        req.paused = raw_clip.value("paused", false);
                        const auto layer = raw_clip.value("layer", 0u);
                        if (layer >= model_layer_count)
                            fail("model.invalid_layer", "Model layer must be in [0, 7].");
                        req.layer = static_cast<std::uint8_t>(layer);
                        if (raw_clip.contains("mode") || raw_clip.contains("weight") ||
                            raw_clip.contains("mask")) {
                            ModelLayerSettings settings;
                            const auto mode = raw_clip.value("mode", std::string("override"));
                            if (mode != "override" && mode != "additive")
                                fail("model.invalid_layer", "Invalid Model layer mode.");
                            settings.mode = mode == "additive" ? ModelLayerMode::Additive
                                                               : ModelLayerMode::Override;
                            settings.weight = raw_clip.value("weight", 1.0);
                            for (const auto& name : array(raw_clip, "mask"))
                                if (!settings.mask
                                         .insert(resolve_writable_node(name.get<std::string>()))
                                         .second)
                                    fail("model.invalid_layer",
                                         "Duplicate resolved Model mask node.");
                            req.layer_settings = std::move(settings);
                        }
                        auto played = probe.play(catalog, req, false);
                        if (!played)
                            fail(played.error().code, played.error().message);
                        Json item{{"clip", req.clip}};
                        if (req.clip_asset)
                            item["clipAsset"] = {{"kind", "asset"}, {"id", req.clip_asset->text()}};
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
        if (!authored.value("_controllerSpawnCatalog", false))
            return lower_occurrence(authored, std::nullopt);
        Json catalog{{"scenes", Json::array()},
                     {"sourceRevision", record.prepared.binding_source.source_revision}};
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
            auto model = lower_occurrence(Json{{"asset", authored.at("asset")}}, scene);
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
                materials.push_back(
                    {{"node", node}, {"slots", slots}, {"name", source.nodes[node].name}});
                if (mesh)
                    materials.back()["mesh"] = *mesh;
            }
            Json node_bindings = Json::object();
            for (const auto& binding : record.bindings)
                if (const auto target = resolve_model_name(
                        source, record.bindings, ModelBindingKind::Node, scene, binding.key);
                    target)
                    node_bindings[binding.key] = target.value().index;
            catalog["scenes"].push_back(
                {{"name", source.scenes[scene].name},
                 {"model", std::move(model)},
                 {"roots", subtrees.value().roots},
                 {"nodeMaterials", std::move(materials)},
                 {"unlitMaterials", unlit_materials},
                 {"rootKeys", collect_keys(ModelBindingKind::Node, scene, node_names)},
                 {"nodeBindings", std::move(node_bindings)},
                 {"textureKeys",
                  collect_keys(ModelBindingKind::Material, scene, source.materials)}});
        }
        return catalog;
    };
}

Json lower_spatial_authoring_project(const Json& project, const NativeMessageProjection& messages,
                                     bool include_archetype_stacks,
                                     const ModelAttachmentLowerer& lower_model)
{
    const auto lower_composition_value = [](Json& value) {
        value = lower_spatial_composition_value(std::move(value));
    };
    const auto lower_signal = [&](Json& signal) {
        for (auto& source : signal.at("payload"))
            if (source.contains("literal"))
                lower_composition_value(source["literal"]);
    };
    const auto lower_track = [&](Json& track) {
        if (track.contains("markers"))
            for (auto& marker : track["markers"])
                if (marker.contains("signal") && marker["signal"].is_object())
                    lower_signal(marker["signal"]);
    };
    Json reactive_defaults = Json::object();
    if (!object(project, "stages").empty() || !object(project, "compositions").empty() ||
        !object(project, "rooms").empty())
        (void)material_interfaces(project, &reactive_defaults);
    const auto lower_node = [&](const auto& self, Json node, const std::string& path) -> Json {
        if (node.contains("model")) {
            if (!lower_model)
                throw NativeCompileDiagnostic(path + "/model", "model.preparation_required",
                                              "Model requires pinned physical preparation.");
            auto lowered = lower_model(node.at("model"), path + "/model");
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
            owner[key] = {{"material", lowered.at("material")},
                          {"parameters", lowered.value("materialParameters", Json::array())},
                          {"textures", lowered.value("materialTextures", Json::array())}};
            const auto id = owner[key].at("material").at("id").get<std::string>();
            if (!reactive_defaults.contains(id))
                return;
            auto& parameters = owner[key]["parameters"];
            for (const auto& driver : node.value("reactiveDrivers", Json::array())) {
                if (string(driver, "property") != "materialParameter")
                    continue;
                const auto name = string(driver, "parameter");
                if (!reactive_defaults.at(id).contains(name) ||
                    std::ranges::any_of(parameters, [&](const auto& parameter) {
                        return string(parameter, "name") == name;
                    }))
                    continue;
                parameters.push_back(
                    {{"name", name},
                     {"type", "float"},
                     {"source",
                      {{"kind", "literal"},
                       {"value",
                        {{"type", "float"}, {"value", reactive_defaults.at(id).at(name)}}}}}});
            }
            std::sort(parameters.begin(), parameters.end(), [](const auto& a, const auto& b) {
                return string(a, "name") < string(b, "name");
            });
        };
        lower_application(node);
        lower_application(node, "flattenMaterialApplication");
        if (node.contains("composition"))
            node["composition"] = reference(node.at("composition"), "composition");
        if (node.contains("controller")) {
            auto& controller = node["controller"];
            controller["script"] = reference(controller.at("script"), "script");
            if (controller.contains("dependencies"))
                for (const auto& [field, kind] : {std::pair{"assets", "asset"},
                                                  {"models", "asset"},
                                                  {"materials", "material"},
                                                  {"animations", "animation"},
                                                  {"compositions", "composition"},
                                                  {"audio", "asset"},
                                                  {"stages", "stage"}})
                    if (controller["dependencies"].contains(field))
                        for (auto& entry : controller["dependencies"][field])
                            entry = reference(entry, kind);
        }
        if (node.contains("motion"))
            node["motion"]["track"] = reference(node["motion"].at("track"), "motion-track");
        if (node.contains("inputs"))
            for (auto& value : node["inputs"])
                lower_composition_value(value);
        if (node.contains("mesh")) {
            auto& mesh = node["mesh"];
            if (mesh.contains("texture"))
                mesh["texture"] = reference(mesh.at("texture"), "asset");
            lower_application(mesh);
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
            for (auto& region : node["inputRegions"])
                lower_region(region);
        if (node.contains("children"))
            for (auto& child : node["children"]) {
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
            for (auto& entry : lowered["cast"]) {
                entry["character"] = reference(entry.at("character"), "character");
                entry["condition"] = condition(entry.at("condition"));
            }
        if (lowered.contains("motionTracks") && lowered.at("motionTracks").empty())
            lowered.erase("motionTracks");
        if (lowered.contains("motionTracks"))
            for (auto& track : lowered["motionTracks"])
                lower_track(track);
        if (lowered.contains("inputs")) {
            for (auto& input : lowered["inputs"])
                lower_composition_value(input.at("default"));
            if (lowered["inputs"].empty())
                lowered.erase("inputs");
        }
        if (lowered.contains("signals") && lowered["signals"].empty())
            lowered.erase("signals");
        for (auto& node : lowered["nodes"]) {
            const auto path = source_path + "/nodes/@" + escape(string(node, "id"));
            node = lower_node(lower_node, std::move(node), path);
        }
        return lowered;
    };
    Json result = Json::object();
    for (const auto* family : {"stages", "compositions"}) {
        const auto& records = object(project, family);
        if (records.empty())
            continue;
        auto& output = result[family] = Json::array();
        for (const auto& [id, record] : records.items()) {
            output.push_back(lower_definition(
                record.at("data"), id, std::string("/") + family + "/" + escape(id) + "/data"));
        }
    }
    for (const auto& [id, record] : object(project, "motion-tracks").items()) {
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
        for (auto& mount : mounts) {
            if (mount.contains("inline")) {
                const auto& inline_data = mount.at("inline");
                const auto local = string(inline_data, "id");
                const auto synthetic =
                    std::string(archetype ? "archetype:" : "room:") + id + ":" + local;
                const auto normalized = authoring::normalize_inline_stage_data(inline_data.dump());
                if (!normalized.accepted)
                    throw std::runtime_error("Invalid inline Stage at " + base + "/stages/" +
                                             std::to_string(mount_index));
                if (!result.contains("stages"))
                    result["stages"] = Json::array();
                result["stages"].push_back(
                    lower_definition(Json::parse(normalized.effective_json), synthetic,
                                     base + "/stages/@" + escape(local) + "/inline"));
                mount.erase("inline");
                mount["slotId"] = local;
                mount["stage"] = {{"kind", "stage"}, {"id", synthetic}};
            } else
                mount["stage"] = reference(mount.at("stage"), "stage");
            if (mount.contains("signalBindings") && mount["signalBindings"].empty())
                mount.erase("signalBindings");
            if (mount.contains("slotClaims"))
                for (auto& claim : mount["slotClaims"]) {
                    if (claim.contains("label"))
                        claim["label"] = lower_authoring_text(
                            project, messages, claim.at("label"),
                            base + "/stages/@" + escape(string(mount, "slotId")) + "/slotClaims/@" +
                                escape(string(claim, "placementId")) + "/label");
                    if (claim.contains("occupants"))
                        for (auto& occupant : claim["occupants"]) {
                            occupant["interactable"] =
                                reference(occupant.at("interactable"), "interactable");
                            occupant["condition"] = condition(occupant.at("condition"));
                        }
                }
            if (data.contains("regionBindings")) {
                for (const auto& binding : data.at("regionBindings")) {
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
    for (const auto& [id, record] : object(project, "rooms").items()) {
        (void)record;
        lower_room_stack(id, false);
    }
    if (include_archetype_stacks)
        for (const auto& [id, record] : object(project, "archetypes").items())
            if (string(record.at("data"), "instanceKind") == "room")
                lower_room_stack(id, true);
    if (project.contains("sessionStages") && !project.at("sessionStages").empty()) {
        auto mounts = project.at("sessionStages");
        for (auto& mount : mounts)
            mount["stage"] = reference(mount.at("stage"), "stage");
        result["sessionStages"] = std::move(mounts);
    }
    return result;
}
} // namespace noveltea::cli
