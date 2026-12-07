#include "native_focused_room_projection.hpp"

#include "localization_semantics.hpp"
#include "native_authoring_shared.hpp"
#include "pseudo_localization.hpp"

#include <algorithm>
#include <functional>
#include <stdexcept>
#include <string_view>

namespace noveltea::cli {
namespace {
using Json = nlohmann::json;

Json nullable(const Json& value, const char* key)
{
    return value.contains(key) ? value.at(key) : Json(nullptr);
}

Json ref_id(const Json& value)
{
    return value.is_null() ? Json(nullptr) : value.at("$ref").at("id");
}

Json selected(const Json& value, const Json& fallback)
{
    return value.is_null() ? fallback : value;
}

Json find_by(const Json& values, const char* field, const Json& id)
{
    const auto item =
        std::ranges::find_if(values, [&](const auto& value) { return value.at(field) == id; });
    return item == values.end() ? Json(nullptr) : *item;
}

Json first_or(const Json& values, const Json& value)
{
    if (!value.is_null())
        return value;
    if (values.empty())
        throw std::runtime_error("Focused Character has no resolvable presentation choice.");
    return values.front();
}

std::string cursor_name(const Json& target)
{
    if (target.at("kind") == "system")
        return target.at("cursor").get<std::string>();
    if (target.at("kind") == "named")
        return target.at("id").get<std::string>();
    return "none";
}

class RoomText {
    const Json& model;
    const std::string locale;

    std::string resolve(const std::string& id, std::string source) const
    {
        if (locale == authoring::pseudo_preview_locale)
            return authoring::pseudo_localize_text(source).text;
        auto current = locale;
        std::set<std::string> seen;
        const auto& translations = model.at("translations");
        const auto& locales = model.at("locales");
        const auto source_locale = model.at("sourceLocale").get<std::string>();
        while (!current.empty() && current != source_locale && seen.insert(current).second) {
            if (translations.contains(current) && translations.at(current).contains(id)) {
                const auto& translation = translations.at(current).at(id);
                if (translation.value("useSource", false))
                    return source;
                return translation.at("text").get<std::string>();
            }
            if (!locales.contains(current))
                break;
            const auto parent = nullable(locales.at(current), "parentLocale");
            current = parent.is_null() ? source_locale : parent.get<std::string>();
        }
        return source;
    }

public:
    RoomText(const Json& project, std::string active)
        : model(project.at("localization")), locale(std::move(active))
    {
    }

    std::string structured(const std::string& path, const Json& value) const
    {
        const auto id =
            model.at("structuredMessageIds")
                .value(path, authoring::native_localization_structured_message_id(path));
        return resolve(id, value.get<std::string>());
    }

    Json text(const std::string& path, const Json& value) const
    {
        const auto& source = value.at("source");
        if (source.at("kind") == "lua-expression")
            return value;
        std::string resolved;
        if (source.at("kind") == "inline")
            resolved = structured(path, source.at("text"));
        else {
            bool found = false;
            for (const auto& [id, message] : model.at("messages").items())
                if (message.at("kind") == "named" && message.at("key") == source.at("key")) {
                    resolved = resolve(id, message.at("source").get<std::string>());
                    found = true;
                    break;
                }
            if (!found && locale == authoring::pseudo_preview_locale)
                resolved = authoring::pseudo_localize_text("").text;
        }
        return {{"markup", value.at("markup")},
                {"source", {{"kind", "resolved"}, {"text", resolved}}}};
    }
};

Json condition(const Json& value, std::set<std::string>* variables)
{
    const auto kind = value.at("kind").get<std::string>();
    if (kind == "always" || kind == "lua-predicate")
        return value;
    if (kind == "not")
        return {{"kind", kind}, {"condition", condition(value.at("condition"), variables)}};
    if (kind == "all" || kind == "any") {
        auto children = Json::array();
        for (const auto& child : value.at("conditions"))
            children.push_back(condition(child, variables));
        return {{"kind", kind}, {"conditions", children}};
    }
    if (kind == "variable-comparison") {
        const auto id = ref_id(value.at("variable")).get<std::string>();
        if (variables)
            variables->insert(id);
        Json output{{"kind", kind}, {"variableId", id}, {"operator", value.at("operator")}};
        if (value.contains("value"))
            output["value"] = value.at("value");
        return output;
    }
    return {{"kind", "runtime-only"}, {"conditionKind", kind}};
}

Json visual(const Json& value, std::set<std::string>& animations)
{
    if (value.is_null())
        return nullptr;
    if (value.at("kind") == "image")
        return {{"kind", "image"}, {"assetId", ref_id(value.at("image"))}};
    const auto id = ref_id(value.at("animation")).get<std::string>();
    animations.insert(id);
    return {{"kind", "animation"},
            {"animationId", id},
            {"motionId", value.at("motionId")},
            {"playback", value.at("playback")}};
}

Json effective_material(const Json& inherited, const Json& specialization)
{
    const auto material =
        selected(nullable(specialization, "material"), nullable(inherited, "material"));
    if (material.is_null())
        return nullptr;
    Json result{{"material", material}};
    for (const auto* field : {"parameters", "textures"}) {
        result[field] = selected(nullable(inherited, field), Json::object());
        if (specialization.contains(field))
            result[field].update(specialization.at(field));
    }
    return result;
}

Json character_visual(const Json& data, const Json& cast, std::set<std::string>& animations)
{
    const auto& defaults = data.at("defaults");
    const auto profile =
        first_or(data.at("profiles"),
                 find_by(data.at("profiles"), "id",
                         selected(nullable(cast, "profileId"), defaults.at("profileId"))));
    const auto requested_pose = selected(nullable(cast, "poseId"), profile.at("defaultPoseId"));
    const auto pose =
        first_or(profile.at("poses"), find_by(profile.at("poses"), "id", requested_pose));
    const auto expression =
        first_or(data.at("expressions"),
                 find_by(data.at("expressions"), "id",
                         selected(nullable(cast, "expressionId"), defaults.at("expressionId"))));
    const auto appearance_id =
        selected(nullable(cast, "appearanceId"), defaults.at("appearanceId"));
    const auto idle_id = selected(nullable(cast, "idleId"), nullable(defaults, "idleId"));
    const auto idle = find_by(data.at("idles"), "id", idle_id);
    if (!idle_id.is_null() && idle.is_null())
        throw std::runtime_error("Focused Character idle is missing.");
    const auto profile_id = profile.at("id");
    auto expression_overrides = find_by(expression.at("profiles"), "profileId", profile_id);
    if (expression_overrides.is_null() && expression.at("id") != defaults.at("expressionId")) {
        const auto fallback = find_by(data.at("expressions"), "id", defaults.at("expressionId"));
        if (!fallback.is_null())
            expression_overrides = find_by(fallback.at("profiles"), "profileId", profile_id);
    }
    const auto appearance = find_by(data.at("appearances"), "id", appearance_id);
    const auto appearance_overrides =
        appearance.is_null() ? Json(nullptr)
                             : find_by(appearance.at("profiles"), "profileId", profile_id);
    auto layers = Json::array();
    for (const auto& definition : profile.at("layers")) {
        auto layer = find_by(pose.at("layers"), "layerId", definition.at("id"));
        if (layer.is_null())
            continue;
        for (const Json* overrides :
             std::initializer_list<const Json*>{&expression_overrides, &appearance_overrides})
            if (!overrides->is_null()) {
                const auto patch = find_by(overrides->at("layers"), "layerId", definition.at("id"));
                if (!patch.is_null())
                    for (const auto* field : {"visual", "materialApplication", "visible"})
                        if (patch.contains(field))
                            layer[field] = patch.at(field);
            }
        auto output = lower_focused_material_application(layer.at("materialApplication"));
        output.update({{"id", definition.at("id")},
                       {"role", definition.at("role")},
                       {"visual", visual(layer.at("visual"), animations)},
                       {"offset", layer.at("offset")},
                       {"scale", layer.at("scale")},
                       {"anchor", layer.at("anchor")},
                       {"visible", layer.at("visible")}});
        layers.push_back(std::move(output));
    }
    return {{"profileId", profile_id},
            {"requestedPoseId", requested_pose},
            {"resolvedPoseId", pose.at("id")},
            {"expressionId", expression.at("id")},
            {"appearanceId", appearance_id},
            {"idleId", idle_id},
            {"layers", layers},
            {"idle", idle.is_null() ? Json(nullptr)
                                    : Json{{"kind", idle.at("kind")},
                                           {"amplitude", idle.at("amplitude")},
                                           {"periodMs", idle.at("periodMs")},
                                           {"clock", idle.at("clock")}}}};
}

Json hotspot_target(const Json& target, const std::string& owner_kind, const Json& owner_id)
{
    const auto& kind = target.at("kind");
    if (kind == "none")
        return target;
    if (kind == "owner")
        return {{"kind", "interactable"}, {"interactableId", owner_id}};
    if (kind == "owner-feature")
        return {{"kind", owner_kind + "-feature"},
                {owner_kind + "Id", owner_id},
                {"featureId", target.at("featureId")}};
    if (kind == "exit")
        return {{"kind", "exit"}, {"roomId", owner_id}, {"exitId", target.at("exitId")}};
    const auto& subject = target.at("subject");
    if (subject.at("kind") == "character")
        return {{"kind", "character"}, {"characterId", ref_id(subject.at("character"))}};
    if (subject.at("kind") == "interactable")
        return {{"kind", "interactable"}, {"interactableId", ref_id(subject.at("interactable"))}};
    const auto& feature = subject.at("feature");
    const auto family = feature.at("ownerKind").get<std::string>();
    return {{"kind", family + "-feature"},
            {family + "Id", ref_id(feature.at(family.c_str()))},
            {"featureId", feature.at("featureId")}};
}

Json source_extent(const Json& project, const Json& asset_id)
{
    if (asset_id.is_null())
        throw std::runtime_error("Focused Hotspot has no Image Asset.");
    const auto& asset = project.at("assets").at(asset_id.get<std::string>()).at("data");
    const auto& metadata = asset.at("imageMetadata");
    if (asset.at("kind") != "image" || metadata.is_null() ||
        metadata.at("width").get<unsigned>() > 65535 ||
        metadata.at("height").get<unsigned>() > 65535)
        throw std::runtime_error("Focused Hotspot requires a dimensioned Image Asset.");
    return metadata;
}

bool located_in(const Json& location, const std::string& room_id)
{
    return location.at("kind") == "room" && ref_id(location.at("room")) == room_id;
}

} // namespace

FocusedRoomSemantics lower_focused_room_semantics(const Json& project, const std::string& room_id,
                                                  const std::string& locale)
{
    FocusedRoomSemantics output;
    const auto record = effective_focused_authoring_record(project, "rooms", room_id);
    const auto& room = record.at("data");
    const auto path = "/rooms/" + room_id + "/data";
    const RoomText texts(project, locale);
    const auto lower_condition = [&](const Json& value) {
        return condition(value, &output.condition_variable_ids);
    };
    const auto lower_visual = [&](const Json& value) {
        return visual(value, output.animation_ids);
    };
    output.room = {
        {"roomId", room_id},
        {"recordLabel", record.at("label")},
        {"displayName", texts.structured(path + "/displayName", room.at("displayName"))},
        {"visit", {{"visitIndex", 1}, {"sourceRoomId", nullptr}, {"entryExitId", nullptr}}}};
    auto& world = output.world;
    for (const auto* name : {"animations", "anchors", "placements", "persistentCharacters", "cast",
                             "interactables", "props", "environments", "overlays", "hotspots"})
        world[name] = Json::array();
    const auto& space = room.at("presentationSpace");
    world["presentationSpace"] = {{"size", space.at("size")},
                                  {"bounds", space.at("bounds")},
                                  {"edgePolicy", space.at("edgePolicy")},
                                  {"view", space.at("defaultView")}};
    for (const auto& anchor : room.at("anchors"))
        world["anchors"].push_back({{"id", anchor.at("id")}, {"bounds", anchor.at("bounds")}});
    const auto& background = room.at("background");
    world["background"] = lower_focused_material_application(background.at("materialApplication"));
    world["background"].update({{"assetId", ref_id(background.at("asset"))},
                                {"fit", background.at("fit")},
                                {"color", background.at("color")}});
    for (const auto& placement : room.at("placements")) {
        const auto& presentation = placement.at("presentation");
        const auto layout_id = ref_id(presentation.at("layout"));
        const auto label = presentation.at("label");
        world["placements"].push_back(
            {{"id", placement.at("id")},
             {"bounds", placement.at("bounds")},
             {"layoutOrder", layout_id.is_null() ? Json(nullptr) : presentation.at("layoutOrder")},
             {"layoutId", layout_id},
             {"label", label.is_null() ? Json(nullptr)
                                       : texts.text(path + "/placements/@" +
                                                        placement.at("id").get<std::string>() +
                                                        "/presentation/label",
                                                    label)}});
    }
    for (const auto& entry : room.at("cast")) {
        const auto id = ref_id(entry.at("character")).get<std::string>();
        const auto data = effective_focused_authoring_record(project, "characters", id).at("data");
        const auto& state = data.at("initialWorldState");
        if (!located_in(state.at("location"), room_id))
            continue;
        world["cast"].push_back({{"entryId", entry.at("id")},
                                 {"characterId", id},
                                 {"condition", lower_condition(entry.at("condition"))},
                                 {"placementId", entry.at("placementId")},
                                 {"enabled", state.at("enabled")},
                                 {"visible", state.at("visible")},
                                 {"occurrenceVisible", entry.at("visible")},
                                 {"order", entry.at("order")},
                                 {"visual", character_visual(data, entry, output.animation_ids)}});
    }
    const auto& cursor_defaults = project.at("settings").at("cursors").at("defaults");
    const auto default_cursor = cursor_name(cursor_defaults.at("hotspot").at("kind") == "inherit"
                                                ? cursor_defaults.at("pointer")
                                                : cursor_defaults.at("hotspot"));
    const auto append_hotspot = [&](const Json& hotspot, const std::string& family, const Json& id,
                                    const Json& occurrence, const Json& placement,
                                    const Json& source, const Json& extent,
                                    const std::string& fallback_cursor, bool alpha) {
        const auto cursor = nullable(hotspot, "cursor");
        world["hotspots"].push_back(
            {{"ownerKind", family},
             {"ownerId", id},
             {"occurrenceId", occurrence},
             {"hotspotId", hotspot.at("id")},
             {"label", hotspot.at("label")},
             {"condition", condition(hotspot.at("condition"), nullptr)},
             {"inputOrder", hotspot.at("inputOrder")},
             {"shape", alpha
                           ? Json{{"kind", "alpha"}}
                           : Json{{"kind", "rect"}, {"bounds", hotspot.at("shape").at("bounds")}}},
             {"target", hotspot_target(hotspot.at("target"), family, id)},
             {"cursor", cursor.is_null() ? fallback_cursor : cursor_name(cursor)},
             {"sourceAssetId", source},
             {"sourceWidth", extent.at("width")},
             {"sourceHeight", extent.at("height")},
             {"placementId", placement}});
    };
    if (!room.at("hotspots").empty()) {
        const auto asset = ref_id(background.at("asset"));
        const auto extent = source_extent(project, asset);
        for (const auto& hotspot : room.at("hotspots"))
            append_hotspot(hotspot, "room", room_id, nullptr, nullptr, asset, extent,
                           default_cursor, false);
    }
    auto occurrences = room.at("interactables");
    std::sort(occurrences.begin(), occurrences.end(),
              [](const Json& left, const Json& right) { return left.at("id") < right.at("id"); });
    for (const auto& occurrence : occurrences) {
        const auto id = ref_id(occurrence.at("interactable")).get<std::string>();
        const auto& instances = project.at("interactableInstances");
        if (!instances.contains(id))
            continue;
        const auto& instance = instances.at(id);
        if (!located_in(instance.at("location"), room_id))
            continue;
        const auto data =
            effective_focused_authoring_record(project, "interactables",
                                               ref_id(instance.at("definition")).get<std::string>())
                .at("data");
        const auto& presentation = data.at("presentation");
        auto item = lower_focused_material_application(effective_material(
            presentation.at("materialApplication"), instance.at("materialApplication")));
        item.update({{"occurrenceId", occurrence.at("id")},
                     {"interactableId", id},
                     {"condition", lower_condition(occurrence.at("condition"))},
                     {"placementId", occurrence.at("placementId")},
                     {"visual", lower_visual(presentation.at("visual"))},
                     {"enabled", instance.at("enabled")},
                     {"visible", instance.at("visible")},
                     {"occurrenceVisible", occurrence.at("visible")},
                     {"order", occurrence.at("order")}});
        world["interactables"].push_back(std::move(item));
        const auto& hotspots = presentation.at("hotspots");
        if (hotspots.at("kind") == "none")
            continue;
        const auto& authored_visual = presentation.at("visual");
        Json source = nullptr, extent;
        if (!authored_visual.is_null() && authored_visual.at("kind") == "animation")
            extent = project.at("animations")
                         .at(ref_id(authored_visual.at("animation")).get<std::string>())
                         .at("data")
                         .at("canvas");
        else {
            source =
                authored_visual.is_null() ? Json(nullptr) : ref_id(authored_visual.at("image"));
            extent = source_extent(project, source);
        }
        const auto cursor = nullable(presentation, "cursor");
        const auto fallback = cursor.is_null() ? default_cursor : cursor_name(cursor);
        const bool alpha = hotspots.at("kind") == "visual-alpha";
        for (const auto& hotspot :
             alpha ? Json::array({hotspots.at("hotspot")}) : hotspots.at("hotspots"))
            append_hotspot(hotspot, "interactable", id, occurrence.at("id"),
                           occurrence.at("placementId"), source, extent, fallback, alpha);
    }
    for (const auto& prop : room.at("props")) {
        auto item = lower_focused_material_application(prop.at("materialApplication"));
        item.update({{"propId", prop.at("id")},
                     {"condition", lower_condition(prop.at("condition"))},
                     {"placementId", prop.at("placementId")},
                     {"assetId", ref_id(prop.at("asset"))},
                     {"visible", prop.at("visible")},
                     {"order", prop.at("order")}});
        world["props"].push_back(std::move(item));
    }
    for (const auto& environment : room.at("environments")) {
        auto item = lower_focused_material_application(environment.at("materialApplication"));
        item.update({{"environmentId", environment.at("id")},
                     {"condition", lower_condition(environment.at("condition"))},
                     {"visual", lower_visual(environment.at("visual"))}});
        for (const auto* field :
             {"bounds", "plane", "order", "clock", "scrollPerSecond", "opacity", "visible"})
            item[field] = environment.at(field);
        world["environments"].push_back(std::move(item));
    }
    for (const auto& overlay : room.at("overlays"))
        world["overlays"].push_back({{"overlayId", overlay.at("id")},
                                     {"condition", lower_condition(overlay.at("condition"))},
                                     {"layoutId", ref_id(overlay.at("layout"))},
                                     {"visible", overlay.at("visible")},
                                     {"order", overlay.at("order")}});
    output.ui = {{"description", texts.text(path + "/description", room.at("description"))},
                 {"exits", Json::array()}};
    for (const auto& exit : room.at("exits"))
        output.ui["exits"].push_back(
            {{"exitId", exit.at("id")},
             {"label",
              texts.structured(path + "/exits/@" + exit.at("id").get<std::string>() + "/label",
                               exit.at("label"))},
             {"direction", exit.at("direction")},
             {"targetRoomId", ref_id(exit.at("target"))},
             {"condition", lower_condition(exit.at("condition"))}});
    output.layout_mounts = Json::array();
    const auto& system_layouts = project.at("settings").at("ui").at("systemLayouts");
    output.layout_mounts.push_back({{"instanceId", "game-hud"},
                                    {"layoutId", ref_id(nullable(system_layouts, "game-hud"))},
                                    {"mount", {{"kind", "game-hud"}}}});
    for (const auto& overlay : world.at("overlays"))
        output.layout_mounts.push_back(
            {{"instanceId", "room-overlay:" + overlay.at("overlayId").get<std::string>()},
             {"layoutId", overlay.at("layoutId")},
             {"mount",
              {{"kind", "room-overlay"},
               {"overlayId", overlay.at("overlayId")},
               {"order", overlay.at("order")},
               {"visible", overlay.at("visible")}}}});
    for (const auto& placement : world.at("placements"))
        if (!placement.at("layoutId").is_null())
            output.layout_mounts.push_back(
                {{"instanceId", "room-placement:" + placement.at("id").get<std::string>()},
                 {"layoutId", placement.at("layoutId")},
                 {"mount",
                  {{"kind", "room-placement"},
                   {"placementId", placement.at("id")},
                   {"order", placement.at("layoutOrder")}}}});
    for (auto& mount : output.layout_mounts) {
        const auto& id = mount.at("layoutId");
        mount["scalePolicy"] =
            id.is_null()
                ? Json{{"ui", "inherit"}, {"text", "inherit"}}
                : selected(nullable(project.at("layouts").at(id.get<std::string>()).at("data"),
                                    "scalePolicy"),
                           Json{{"ui", "inherit"}, {"text", "inherit"}});
    }
    std::sort(output.layout_mounts.begin(), output.layout_mounts.end(),
              [](const Json& a, const Json& b) { return a.at("instanceId") < b.at("instanceId"); });
    return output;
}

Json lower_focused_room_layout_mounts(const Json& mounts, const Json& layout_documents,
                                      const std::set<std::string>& executable_rml_layouts)
{
    auto result = Json::array();
    for (auto mount : mounts) {
        const auto& id = mount.at("layoutId");
        if (id.is_null()) {
            if (mount.at("mount").at("kind") != "game-hud")
                throw std::runtime_error("Only the game HUD may use a built-in Room Layout.");
            mount.update({{"source", {{"kind", "builtin-game-hud"}}},
                          {"scriptEnabled", false},
                          {"containsDedicatedLuaSource", false},
                          {"containsExecutableRmlLua", false},
                          {"contract", nullptr},
                          {"scalePolicy", {{"ui", "inherit"}, {"text", "inherit"}}}});
        } else {
            const auto layout = find_by(layout_documents, "layoutId", id);
            if (layout.is_null())
                throw std::runtime_error("Room mount is outside the prepared Layout catalog: " +
                                         id.get<std::string>());
            auto lua = layout.at("lua");
            if (lua.at("kind") != "inline")
                throw std::runtime_error("Room dedicated Layout Lua must be inline.");
            auto text = lua.at("text").get<std::string>();
            // The native Room decoder strips a UTF-8 BOM before checking
            // dedicated source presence.
            const bool contains_lua =
                text.starts_with("\xef\xbb\xbf") ? text.size() > 3 : !text.empty();
            mount.update({{"source",
                           {{"kind", "authored"},
                            {"layoutKind", layout.at("layoutKind")},
                            {"templateId", layout.at("templateId")},
                            {"sourceUrl", layout.at("sourceUrl")},
                            {"defaultParent", layout.at("defaultParent")},
                            {"scopedStyles", layout.at("scopedStyles")},
                            {"scriptNamespace", layout.at("script").at("namespace")},
                            {"rml", layout.at("rml")},
                            {"rcss", layout.at("rcss")},
                            {"lua", lua}}},
                          {"scriptEnabled", layout.at("script").at("enabled")},
                          {"containsDedicatedLuaSource", contains_lua},
                          {"containsExecutableRmlLua",
                           executable_rml_layouts.contains(id.get<std::string>())},
                          {"contract", layout.at("contract")}});
        }
        result.push_back(std::move(mount));
    }
    return result;
}
} // namespace noveltea::cli
