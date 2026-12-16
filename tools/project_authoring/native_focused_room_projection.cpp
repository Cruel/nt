#include "native_focused_room_projection.hpp"
#include <noveltea/core/json_access.hpp>
#include <jsoncons_ext/jsonpointer/jsonpointer.hpp>
#include "contracts.hpp"

#include <noveltea/core/spatial_math.hpp>

#include "localization_semantics.hpp"
#include "native_authoring_messages.hpp"
#include "native_authoring_shared.hpp"
#include "pseudo_localization.hpp"
#include "source_analysis.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string_view>

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = core::json_access;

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
    const auto item = std::find_if(values.array_range().begin(), values.array_range().end(),
                                   [&](const auto& value) { return value.at(field) == id; });
    return item == values.array_range().end() ? Json(nullptr) : *item;
}

Json first_or(const Json& values, const Json& value)
{
    if (!value.is_null())
        return value;
    if (values.empty())
        throw std::runtime_error("Focused Character has no resolvable presentation choice.");
    return values.at(0);
}

// This is a disposable query/visual catalogue, not a second accepted Room
// source format. Only Stage geometry and the Room's claims supply its slots.
Json focused_room_slot_catalogue(const Json& project, const Json& room)
{
    Json result = Json::object({{"placements", Json::array()},
                                {"interactables", Json::array()},
                                {"cast", Json::array()},
                                {"overlays", Json::array()}});
    const auto transform = [](const Json& node) {
        const Json value = node.contains("transform") ? node.at("transform") : Json(Json::object());
        const auto vec = [&](const char* name, Vec3 fallback) {
            if (!value.contains(name))
                return fallback;
            const auto& v = value.at(name);
            return Vec3{v[0].as<float>(), v[1].as<float>(), v[2].as<float>()};
        };
        return core::Transform{vec("position", {}), core::euler_yxz_degrees(vec("rotationDeg", {})),
                               vec("scale", {1, 1, 1}), vec("pivot", {})};
    };
    for (const auto& mount : room.at("stages").array_range()) {
        Json stage;
        std::string slot;
        if (mount.contains("inline")) {
            const auto normalized =
                authoring::normalize_inline_stage_data(json_access::dump(mount.at("inline")));
            if (!normalized.accepted)
                throw std::runtime_error("Invalid focused Inline Stage.");
            stage = json_access::parse(normalized.effective_json).value();
            slot = mount.at("inline").at("id").as<std::string>();
        } else {
            stage = project.at("stages").at(ref_id(mount.at("stage")).as<std::string>()).at("data");
            slot = mount.at("slotId").as<std::string>();
        }
        const auto& roots = stage.at("nodes");
        const Json* lens = nullptr;
        const auto cameras = [&](const auto& self, const Json& nodes) -> void {
            for (const auto& node : nodes.array_range()) {
                if (!lens && node.contains("camera") &&
                    node.at("camera").at("projection") == "canvas-2d" &&
                    (!mount.contains("camera") || mount.at("camera") == node.at("id")))
                    lens = &node.at("camera");
                if (node.contains("children"))
                    self(self, node.at("children"));
            }
        };
        cameras(cameras, roots);
        const auto find_path = [&](const Json& path, core::Mat4& world) -> const Json* {
            const auto* nodes = &roots;
            const Json* node = nullptr;
            for (const auto& part : path.array_range()) {
                if (!nodes)
                    return nullptr;
                const auto found =
                    std::find_if(nodes->array_range().begin(), nodes->array_range().end(),
                                 [&](const auto& value) { return value.at("id") == part; });
                if (found == nodes->array_range().end())
                    return nullptr;
                node = &*found;
                const auto local = core::local_matrix(transform(*node));
                if (!local)
                    return nullptr;
                world = core::multiply(world, *local);
                nodes = node->contains("children") ? &node->at("children") : nullptr;
            }
            return node;
        };
        const Json claims =
            mount.contains("slotClaims") ? mount.at("slotClaims") : Json(Json::array());
        for (const auto& claim : claims.array_range()) {
            auto world = core::identity_matrix;
            const auto* node = find_path(claim.at("node"), world);
            if (!lens || !node || !node->contains("bounds"))
                continue;
            const auto& bounds = node->at("bounds");
            const auto& size = lens->at("referenceSize");
            const auto x = bounds.at("x").as<float>(), y = bounds.at("y").as<float>();
            const auto w = bounds.at("width").as<float>(), h = bounds.at("height").as<float>();
            const auto sw = size[0].as<float>(), sh = size[1].as<float>();
            const auto a = core::transform_point(world, {x, y, 0});
            float left = a.x, right = a.x, top = a.y, bottom = a.y;
            for (const auto dx : {0.f, w})
                for (const auto dy : {0.f, h}) {
                    const auto p = core::transform_point(world, {x + dx, y + dy, 0});
                    left = std::min(left, p.x);
                    right = std::max(right, p.x);
                    top = std::min(top, p.y);
                    bottom = std::max(bottom, p.y);
                }
            const Json layout =
                node->contains("canvasLayout") ? node->at("canvasLayout") : Json(Json::object());
            const bool bounded = json_access::value_or(layout, "mode", std::string("")) == "bounds";
            result["placements"].push_back(Json::object(
                {{"id", claim.at("placementId")},
                 {"slotId", slot},
                 {"bounds", Json::object({{"x", left / sw},
                                          {"y", top / sh},
                                          {"width", (right - left) / sw},
                                          {"height", (bottom - top) / sh}})},
                 {"presentation",
                  Json::object({{"label", nullable(claim, "label")},
                                {"layout", bounded ? layout.at("layout") : Json(nullptr)},
                                {"layoutOrder",
                                 bounded ? json_access::value_or(layout, "order", 0) : 0}})}}));
            const Json occupants =
                claim.contains("occupants") ? claim.at("occupants") : Json(Json::array());
            for (auto occupant : occupants.array_range()) {
                occupant["placementId"] = claim.at("placementId");
                occupant["visible"] = json_access::value_or(occupant, "visible", true);
                occupant["order"] = json_access::value_or(*node, "painterOrder", 0);
                result["interactables"].push_back(std::move(occupant));
            }
        }
        const auto layouts = [&](const auto& self, const Json& nodes) -> void {
            for (const auto& node : nodes.array_range()) {
                if (node.contains("canvasLayout") &&
                    node.at("canvasLayout").at("mode") == "screen") {
                    const auto& layout = node.at("canvasLayout");
                    result["overlays"].push_back(Json::object(
                        {{"id", node.at("id")},
                         {"layout", layout.at("layout")},
                         {"condition", (layout.contains("condition")
                                            ? layout.at("condition")
                                            : Json(Json::object({{"kind", "always"}})))},
                         {"visible", json_access::value_or(node, "visible", true)},
                         {"order", json_access::value_or(layout, "order", 0)}}));
                }
                if (node.contains("children"))
                    self(self, node.at("children"));
            }
        };
        layouts(layouts, roots);
        const Json stage_cast = stage.contains("cast") ? stage.at("cast") : Json(Json::array());
        for (auto cast : stage_cast.array_range()) {
            auto world = core::identity_matrix;
            const auto* node = find_path(cast.at("node"), world);
            if (!node)
                continue;
            // The synthetic slot exists only in the bounded resolver's visual
            // catalogue; actual positioning uses the Stage cast node path.
            const auto cast_id = cast.at("id").as<std::string>();
            const auto entry_id = "stage-" + slot + "-" + cast_id;
            const auto placement = entry_id + "-preview";
            result["placements"].push_back(Json::object(
                {{"id", placement},
                 {"slotId", slot},
                 {"bounds", Json::object({{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}})},
                 {"presentation",
                  Json::object({{"label", nullptr}, {"layout", nullptr}, {"layoutOrder", 0}})}}));
            cast["id"] = entry_id;
            cast["stageSlotId"] = slot;
            cast["stageNodePath"] = Json(cast.at("node"));
            cast["placementId"] = placement;
            cast["visible"] = json_access::value_or(cast, "visible", true);
            cast["order"] = json_access::value_or(*node, "painterOrder", 0);
            result["cast"].push_back(std::move(cast));
        }
    }
    return result;
}

std::string cursor_name(const Json& target)
{
    if (target.at("kind") == "system")
        return target.at("cursor").as<std::string>();
    if (target.at("kind") == "named")
        return target.at("id").as<std::string>();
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
        const auto source_locale = model.at("sourceLocale").as<std::string>();
        while (!current.empty() && current != source_locale && seen.insert(current).second) {
            if (translations.contains(current) && translations.at(current).contains(id)) {
                const auto& translation = translations.at(current).at(id);
                if (json_access::value_or(translation, "useSource", false))
                    return source;
                return translation.at("text").as<std::string>();
            }
            if (!locales.contains(current))
                break;
            const auto parent = nullable(locales.at(current), "parentLocale");
            current = parent.is_null() ? source_locale : parent.as<std::string>();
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
            json_access::value_or(model.at("structuredMessageIds"), path,
                                  authoring::native_localization_structured_message_id(path));
        return resolve(id, value.as<std::string>());
    }

    Json text(const std::string& path, const Json& value) const
    {
        const auto& source = value.at("source");
        if (source.at("kind") == "lua-expression")
            return Json::object({{"markup", value.at("markup")},
                                 {"source", Json::object({{"kind", "lua-expression"},
                                                          {"source", source.at("source")}})}});
        std::string resolved;
        if (source.at("kind") == "inline")
            resolved = structured(path, source.at("text"));
        else {
            bool found = false;
            for (const auto& [id, message] : model.at("messages").object_range())
                if (message.at("kind") == "named" && message.at("key") == source.at("key")) {
                    resolved = resolve(id, message.at("source").as<std::string>());
                    found = true;
                    break;
                }
            if (!found && locale == authoring::pseudo_preview_locale)
                resolved = authoring::pseudo_localize_text("").text;
        }
        return Json::object({{"markup", value.at("markup")},
                             {"source", Json::object({{"kind", "resolved"}, {"text", resolved}})}});
    }
};

Json condition(const Json& value, std::set<std::string>* variables)
{
    const auto kind = value.at("kind").as<std::string>();
    if (kind == "always")
        return Json::object({{"kind", kind}});
    if (kind == "lua-predicate")
        return Json::object({{"kind", kind}, {"source", value.at("source")}});
    if (kind == "not")
        return Json::object(
            {{"kind", kind}, {"condition", condition(value.at("condition"), variables)}});
    if (kind == "all" || kind == "any") {
        Json children = Json::array();
        for (const auto& child : value.at("conditions").array_range())
            children.push_back(condition(child, variables));
        return Json::object({{"kind", kind}, {"conditions", children}});
    }
    if (kind == "variable-comparison") {
        const auto id = ref_id(value.at("variable")).as<std::string>();
        if (variables)
            variables->insert(id);
        Json output =
            Json::object({{"kind", kind}, {"variableId", id}, {"operator", value.at("operator")}});
        if (value.contains("value"))
            output["value"] = value.at("value");
        return output;
    }
    return Json::object({{"kind", "runtime-only"}, {"conditionKind", kind}});
}

Json visual(const Json& value, std::set<std::string>& animations)
{
    if (value.is_null())
        return nullptr;
    if (value.at("kind") == "image")
        return Json::object({{"kind", "image"}, {"assetId", ref_id(value.at("image"))}});
    const auto id = ref_id(value.at("animation")).as<std::string>();
    animations.insert(id);
    return Json::object({{"kind", "animation"},
                         {"animationId", id},
                         {"motionId", value.at("motionId")},
                         {"playback", value.at("playback")}});
}

Json effective_material(const Json& inherited, const Json& specialization)
{
    const auto material =
        selected(nullable(specialization, "material"), nullable(inherited, "material"));
    if (material.is_null())
        return nullptr;
    Json result = Json::object({{"material", material}});
    for (const auto* field : {"parameters", "textures"}) {
        result[field] = selected(nullable(inherited, field), Json::object());
        if (specialization.contains(field))
            result[field].merge_or_update(specialization.at(field));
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
    const bool model =
        json_access::value_or(profile, "kind", std::string("layered-2d")) == "model-3d";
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
    Json layers = Json::array();
    const Json layer_definitions = model ? Json(Json::array()) : profile.at("layers");
    for (const auto& definition : layer_definitions.array_range()) {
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
        output.merge_or_update(static_cast<const Json&>(
            Json::object({{"id", definition.at("id")},
                          {"role", definition.at("role")},
                          {"visual", visual(layer.at("visual"), animations)},
                          {"offset", layer.at("offset")},
                          {"scale", layer.at("scale")},
                          {"anchor", layer.at("anchor")},
                          {"visible", layer.at("visible")}})));
        layers.push_back(std::move(output));
    }
    Json result =
        Json::object({{"profileId", profile_id},
                      {"requestedPoseId", requested_pose},
                      {"resolvedPoseId", pose.at("id")},
                      {"expressionId", expression.at("id")},
                      {"appearanceId", appearance_id},
                      {"idleId", idle_id},
                      {"layers", layers},
                      {"idle", idle.is_null() ? Json(nullptr)
                                              : Json::object({{"kind", idle.at("kind")},
                                                              {"amplitude", idle.at("amplitude")},
                                                              {"periodMs", idle.at("periodMs")},
                                                              {"clock", idle.at("clock")}})}});
    if (model)
        result["kind"] = "model-3d";
    return result;
}

Json hotspot_target(const Json& target, const std::string& owner_kind, const Json& owner_id)
{
    const auto& kind = target.at("kind");
    if (kind == "none")
        return target;
    if (kind == "owner")
        return Json::object({{"kind", "interactable"}, {"interactableId", owner_id}});
    if (kind == "owner-feature")
        return Json::object({{"kind", owner_kind + "-feature"},
                             {owner_kind + "Id", owner_id},
                             {"featureId", target.at("featureId")}});
    if (kind == "exit")
        return Json::object(
            {{"kind", "exit"}, {"roomId", owner_id}, {"exitId", target.at("exitId")}});
    const auto& subject = target.at("subject");
    if (subject.at("kind") == "character")
        return Json::object(
            {{"kind", "character"}, {"characterId", ref_id(subject.at("character"))}});
    if (subject.at("kind") == "interactable")
        return Json::object(
            {{"kind", "interactable"}, {"interactableId", ref_id(subject.at("interactable"))}});
    const auto& feature = subject.at("feature");
    const auto family = feature.at("ownerKind").as<std::string>();
    return Json::object({{"kind", family + "-feature"},
                         {family + "Id", ref_id(feature.at(family.c_str()))},
                         {"featureId", feature.at("featureId")}});
}

Json source_extent(const Json& project, const Json& asset_id)
{
    if (asset_id.is_null())
        throw std::runtime_error("Focused Hotspot has no Image Asset.");
    const auto& asset = project.at("assets").at(asset_id.as<std::string>()).at("data");
    const auto& metadata = asset.at("imageMetadata");
    if (asset.at("kind") != "image" || metadata.is_null() ||
        metadata.at("width").as<unsigned>() > 65535 || metadata.at("height").as<unsigned>() > 65535)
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
    const auto catalogue = focused_room_slot_catalogue(project, room);
    const auto path = "/rooms/" + room_id + "/data";
    const RoomText texts(project, locale);
    const auto collect_explicit = [&](const auto& self, const Json& value) -> void {
        if (value.is_object()) {
            if (value.contains("additionalDependencies"))
                for (const auto& target :
                     value.at("additionalDependencies").at("targets").array_range())
                    output.explicit_lua_targets.push_back(target);
            for (const auto& [key, child] : value.object_range())
                if (key != "additionalDependencies")
                    self(self, child);
        } else if (value.is_array()) {
            for (const auto& child : value.array_range())
                self(self, child);
        }
    };
    const auto lower_text = [&](const std::string& path, const Json& value) {
        collect_explicit(collect_explicit, value);
        return texts.text(path, value);
    };
    const auto lower_condition = [&](const Json& value) {
        collect_explicit(collect_explicit, value);
        return condition(value, &output.condition_variable_ids);
    };
    const auto lower_visual = [&](const Json& value) {
        return visual(value, output.animation_ids);
    };
    output.room = Json::object(
        {{"roomId", room_id},
         {"recordLabel", record.at("label")},
         {"displayName", texts.structured(path + "/displayName", room.at("displayName"))},
         {"visit",
          Json::object({{"visitIndex", 1}, {"sourceRoomId", nullptr}, {"entryExitId", nullptr}})}});
    auto& world = output.world;
    for (const auto* name :
         {"animations", "placements", "cast", "interactables", "overlays", "inputRegions"})
        world[name] = Json::array();
    for (const auto& placement : catalogue.at("placements").array_range()) {
        const auto& presentation = placement.at("presentation");
        const auto layout_id = ref_id(presentation.at("layout"));
        const auto label = presentation.at("label");
        world["placements"].push_back(Json::object(
            {{"id", placement.at("id")},
             {"bounds", placement.at("bounds")},
             {"layoutOrder", layout_id.is_null() ? Json(nullptr) : presentation.at("layoutOrder")},
             {"layoutId", layout_id},
             {"label",
              label.is_null()
                  ? Json(nullptr)
                  : lower_text(path + "/stages/@" + placement.at("slotId").as<std::string>() +
                                   "/slotClaims/@" + placement.at("id").as<std::string>() +
                                   "/label",
                               label)}}));
    }
    for (const auto& entry : catalogue.at("cast").array_range()) {
        const auto id = ref_id(entry.at("character")).as<std::string>();
        const auto data = effective_focused_authoring_record(project, "characters", id).at("data");
        const auto& state = data.at("initialWorldState");
        world["cast"].push_back(
            Json::object({{"entryId", entry.at("id")},
                          {"characterId", id},
                          {"condition", lower_condition(entry.at("condition"))},
                          {"placementId", entry.at("placementId")},
                          {"enabled", state.at("enabled")},
                          {"visible", state.at("visible")},
                          {"occurrenceVisible", entry.at("visible")},
                          {"order", entry.at("order")},
                          {"stageSlotId", entry.at("stageSlotId")},
                          {"stageNodePath", entry.at("stageNodePath")},
                          {"visual", character_visual(data, entry, output.animation_ids)}}));
    }
    const auto& cursor_defaults = project.at("settings").at("cursors").at("defaults");
    const auto default_cursor = cursor_name(cursor_defaults.at("hotspot").at("kind") == "inherit"
                                                ? cursor_defaults.at("pointer")
                                                : cursor_defaults.at("hotspot"));
    const auto append_hotspot = [&](const Json& hotspot, const std::string& family, const Json& id,
                                    const Json& occurrence, const Json& placement,
                                    const Json& source, const Json& extent,
                                    const std::string& fallback_cursor) {
        const auto cursor = nullable(hotspot, "cursor");
        collect_explicit(collect_explicit, hotspot.at("condition"));
        world["inputRegions"].push_back(
            Json::object({{"ownerKind", family},
                          {"ownerId", id},
                          {"occurrenceId", occurrence},
                          {"hotspotId", hotspot.at("id")},
                          {"label", hotspot.at("label")},
                          {"condition", condition(hotspot.at("condition"), nullptr)},
                          {"inputOrder", hotspot.at("inputOrder")},
                          {"target", hotspot_target(hotspot.at("target"), family, id)},
                          {"cursor", cursor.is_null() ? fallback_cursor : cursor_name(cursor)},
                          {"sourceAssetId", source},
                          {"sourceWidth", extent.at("width")},
                          {"sourceHeight", extent.at("height")},
                          {"placementId", placement}}));
    };
    auto occurrences = catalogue.at("interactables");
    std::sort(occurrences.array_range().begin(), occurrences.array_range().end(),
              [](const Json& left, const Json& right) { return left.at("id") < right.at("id"); });
    for (const auto& occurrence : occurrences.array_range()) {
        const auto id = ref_id(occurrence.at("interactable")).as<std::string>();
        const auto& instances = project.at("interactableInstances");
        if (!instances.contains(id))
            continue;
        const auto& instance = instances.at(id);
        if (!located_in(instance.at("location"), room_id))
            continue;
        const auto data =
            effective_focused_authoring_record(project, "interactables",
                                               ref_id(instance.at("definition")).as<std::string>())
                .at("data");
        const auto& presentation = data.at("presentation");
        auto item = lower_focused_material_application(effective_material(
            presentation.at("materialApplication"), instance.at("materialApplication")));
        item.merge_or_update(static_cast<const Json&>(
            Json::object({{"occurrenceId", occurrence.at("id")},
                          {"interactableId", id},
                          {"condition", lower_condition(occurrence.at("condition"))},
                          {"placementId", occurrence.at("placementId")},
                          {"visual", lower_visual(presentation.at("visual"))},
                          {"enabled", instance.at("enabled")},
                          {"visible", instance.at("visible")},
                          {"occurrenceVisible", occurrence.at("visible")},
                          {"order", occurrence.at("order")}})));
        world["interactables"].push_back(std::move(item));
        const auto& regions = presentation.at("inputRegions");
        if (presentation.contains("mesh") || regions.empty())
            continue;
        const auto& authored_visual = presentation.at("visual");
        Json source = nullptr, extent;
        if (!authored_visual.is_null() && authored_visual.at("kind") == "animation")
            extent = project.at("animations")
                         .at(ref_id(authored_visual.at("animation")).as<std::string>())
                         .at("data")
                         .at("canvas");
        else {
            source =
                authored_visual.is_null() ? Json(nullptr) : ref_id(authored_visual.at("image"));
            extent = source_extent(project, source);
        }
        const auto cursor = nullable(presentation, "cursor");
        const auto fallback = cursor.is_null() ? default_cursor : cursor_name(cursor);
        for (const auto& region : regions.array_range()) {
            append_hotspot(region, "interactable", id, occurrence.at("id"),
                           occurrence.at("placementId"), source, extent, fallback);
            Json geometry = Json::object({{"shape", region.at("shape")}});
            if (!geometry["shape"].contains("motionTracks"))
                geometry["shape"]["motionTracks"] = Json::array();
            for (const auto* field : {"polygon", "alphaThreshold", "sampleVisualAlpha",
                                      "hitTolerance", "maskMode", "maskIndex"})
                if (region.contains(field))
                    geometry[field] = region.at(field);
            if (region.contains("alphaMask"))
                geometry["alphaMask"] = ref_id(region.at("alphaMask"));
            world["inputRegions"].at(world["inputRegions"].size() - 1)["inputRegion"] =
                std::move(geometry);
        }
    }
    for (const auto& overlay : catalogue.at("overlays").array_range())
        world["overlays"].push_back(
            Json::object({{"overlayId", overlay.at("id")},
                          {"condition", lower_condition(overlay.at("condition"))},
                          {"layoutId", ref_id(overlay.at("layout"))},
                          {"visible", overlay.at("visible")},
                          {"order", overlay.at("order")}}));
    output.ui =
        Json::object({{"description", lower_text(path + "/description", room.at("description"))},
                      {"exits", Json::array()}});
    for (const auto& exit : room.at("exits").array_range())
        output.ui["exits"].push_back(Json::object(
            {{"exitId", exit.at("id")},
             {"label",
              texts.structured(path + "/exits/@" + exit.at("id").as<std::string>() + "/label",
                               exit.at("label"))},
             {"direction", exit.at("direction")},
             {"targetRoomId", ref_id(exit.at("target"))},
             {"condition", lower_condition(exit.at("condition"))}}));
    output.layout_mounts = Json::array();
    const auto& system_layouts = project.at("settings").at("ui").at("systemLayouts");
    output.layout_mounts.push_back(
        Json::object({{"instanceId", "game-hud"},
                      {"layoutId", ref_id(nullable(system_layouts, "game-hud"))},
                      {"mount", Json::object({{"kind", "game-hud"}})}}));
    for (const auto& overlay : world.at("overlays").array_range())
        output.layout_mounts.push_back(Json::object(
            {{"instanceId", "room-overlay:" + overlay.at("overlayId").as<std::string>()},
             {"layoutId", overlay.at("layoutId")},
             {"mount", Json::object({{"kind", "room-overlay"},
                                     {"overlayId", overlay.at("overlayId")},
                                     {"order", overlay.at("order")},
                                     {"visible", overlay.at("visible")}})}}));
    for (const auto& placement : world.at("placements").array_range())
        if (!placement.at("layoutId").is_null())
            output.layout_mounts.push_back(Json::object(
                {{"instanceId", "room-placement:" + placement.at("id").as<std::string>()},
                 {"layoutId", placement.at("layoutId")},
                 {"mount", Json::object({{"kind", "room-placement"},
                                         {"placementId", placement.at("id")},
                                         {"order", placement.at("layoutOrder")}})}}));
    for (auto& mount : output.layout_mounts.array_range()) {
        const auto& id = mount.at("layoutId");
        mount["scalePolicy"] =
            id.is_null()
                ? Json(Json::object({{"ui", "inherit"}, {"text", "inherit"}}))
                : selected(nullable(project.at("layouts").at(id.as<std::string>()).at("data"),
                                    "scalePolicy"),
                           Json::object({{"ui", "inherit"}, {"text", "inherit"}}));
    }
    std::sort(output.layout_mounts.array_range().begin(), output.layout_mounts.array_range().end(),
              [](const Json& a, const Json& b) { return a.at("instanceId") < b.at("instanceId"); });
    return output;
}

Json lower_focused_room_layout_mounts(const Json& mounts, const Json& layout_documents,
                                      const std::set<std::string>& executable_rml_layouts)
{
    Json result = Json::array();
    for (auto mount : mounts.array_range()) {
        const auto& id = mount.at("layoutId");
        if (id.is_null()) {
            if (mount.at("mount").at("kind") != "game-hud")
                throw std::runtime_error("Only the game HUD may use a built-in Room Layout.");
            mount.merge_or_update(static_cast<const Json&>(Json::object(
                {{"source", Json::object({{"kind", "builtin-game-hud"}})},
                 {"scriptEnabled", false},
                 {"containsDedicatedLuaSource", false},
                 {"containsExecutableRmlLua", false},
                 {"contract", nullptr},
                 {"scalePolicy", Json::object({{"ui", "inherit"}, {"text", "inherit"}})}})));
        } else {
            const auto layout = find_by(layout_documents, "layoutId", id);
            if (layout.is_null())
                throw std::runtime_error("Room mount is outside the prepared Layout catalog: " +
                                         id.as<std::string>());
            auto lua = layout.at("lua");
            if (lua.at("kind") != "inline")
                throw std::runtime_error("Room dedicated Layout Lua must be inline.");
            auto text = lua.at("text").as<std::string>();
            // The native Room decoder strips a UTF-8 BOM before checking
            // dedicated source presence.
            const bool contains_lua =
                text.starts_with("\xef\xbb\xbf") ? text.size() > 3 : !text.empty();
            mount.merge_or_update(static_cast<const Json&>(Json::object(
                {{"source", Json::object({{"kind", "authored"},
                                          {"layoutKind", layout.at("layoutKind")},
                                          {"templateId", layout.at("templateId")},
                                          {"sourceUrl", layout.at("sourceUrl")},
                                          {"defaultParent", layout.at("defaultParent")},
                                          {"scopedStyles", layout.at("scopedStyles")},
                                          {"scriptNamespace", layout.at("script").at("namespace")},
                                          {"rml", layout.at("rml")},
                                          {"rcss", layout.at("rcss")},
                                          {"lua", lua}})},
                 {"scriptEnabled", layout.at("script").at("enabled")},
                 {"containsDedicatedLuaSource", contains_lua},
                 {"containsExecutableRmlLua",
                  executable_rml_layouts.contains(id.as<std::string>())},
                 {"contract", layout.at("contract")}})));
        }
        result.push_back(std::move(mount));
    }
    return result;
}

FocusedRoomExecution lower_focused_room_execution(
    const Json& project, const std::string& room_id, const FocusedRoomSemantics& semantics,
    const std::function<std::string(const std::string&)>& read_pinned_source,
    const Json* localized_inline_sources)
{
    FocusedRoomExecution result;
    result.composition = nullptr;
    const auto room = effective_focused_authoring_record(project, "rooms", room_id).at("data");
    const auto records = [&](const std::string& collection) -> const Json& {
        static const Json empty = Json::object();
        const auto* found = json_access::member(project, collection);
        return found ? *found : empty;
    };
    const auto source = [&](const Json& module) {
        if (module.at("kind") == "inline-lua")
            return module.at("source").as<std::string>();
        if (module.at("kind") == "project-file")
            return read_pinned_source(module.at("path").as<std::string>());
        throw std::runtime_error("Unsupported focused Room Script source.");
    };
    const auto analyze = [&](std::string_view path, const std::string& text) {
        auto analysis = authoring::analyze_project_text(path, text, true);
        if (!analysis.complete)
            throw std::runtime_error("Incomplete focused Room source analysis: " +
                                     std::string(path));
        return analysis;
    };
    // Resolve direct and literal bootstrap registrations without executing
    // bootstrap. Match the existing exact > longest prefix > wildcard policy.
    struct Hook {
        std::string selector, module, export_name;
    };
    std::vector<Hook> hooks;
    for (const auto& mapping : room.at("scriptHooks").array_range())
        if (mapping.at("hook") == "resolve") {
            const auto& handler = mapping.at("handler");
            auto name = handler.at("export").as<std::string>();
            const auto begin = name.find_first_not_of(" \t\r\n");
            const auto end = name.find_last_not_of(" \t\r\n");
            hooks.push_back({room_id, ref_id(handler.at("module")).as<std::string>(),
                             begin == name.npos ? "" : name.substr(begin, end - begin + 1)});
        }
    const auto& scripts = records("scripts");
    std::map<std::string, authoring::SourceAnalysis> script_analyses;
    const auto script_analysis = [&](const std::string& id) -> const authoring::SourceAnalysis& {
        if (const auto found = script_analyses.find(id); found != script_analyses.end())
            return found->second;
        if (!scripts.contains(id))
            throw std::runtime_error("Focused Room Script is not admitted: " + id);
        return script_analyses
            .emplace(id, analyze(id + ".lua", source(scripts.at(id).at("data").at("source"))))
            .first->second;
    };
    const auto bootstrap = ref_id(project.at("bootstrapModule")).as<std::string>();
    std::set<std::string> bootstrap_seen;
    std::function<void(const std::string&)> visit_bootstrap = [&](const std::string& id) {
        if (!bootstrap_seen.insert(id).second)
            return;
        // The interactive registry has historically considered inline
        // bootstrap registrations only. File-backed modules are opaque
        // here; a direct Room mapping can still select one.
        if (!scripts.contains(id) ||
            scripts.at(id).at("data").at("source").at("kind") != "inline-lua")
            return;
        const auto& analysis = script_analysis(id);
        for (const auto& hook : analysis.literal_room_hooks) {
            if (hook.hook == "compose")
                throw std::runtime_error("Retired Room hook 'compose'; use 'resolve'.");
            if (hook.hook == "resolve")
                hooks.push_back({hook.selector, hook.module, hook.export_name});
        }
        for (const auto& ref : analysis.recognized_references)
            if (ref.recognized_by == "noveltea.script-module-import")
                visit_bootstrap(ref.id);
    };
    visit_bootstrap(bootstrap);
    std::set<std::string> selectors;
    std::optional<Hook> winner;
    std::size_t best = 0;
    for (const auto& hook : hooks) {
        const auto& selector = hook.selector;
        std::size_t rank = 0;
        if (selector == "*")
            rank = 1;
        else if (selector.size() > 2 && selector.ends_with(".*") &&
                 selector.find('*') == selector.size() - 1 &&
                 room_id.starts_with(selector.substr(0, selector.size() - 1)))
            rank = selector.size();
        else if (selector == room_id)
            rank = room_id.size() + 2;
        if (!rank)
            continue;
        if (!selectors.insert(selector).second)
            throw std::runtime_error("Duplicate focused Room resolve registration: " + selector);
        if (!winner || rank > best) {
            best = rank;
            winner = hook;
        }
    }

    // Keep source evidence, structured condition values, and authority
    // distinct. Never grant query access merely because a record is in the
    // detached physical closure or a matching string occurs in Lua.
    std::set<std::pair<std::string, std::string>> definitions;
    std::set<std::string> variables, locations, draft_characters, draft_interactables;
    std::set<std::tuple<std::string, std::string, std::string>> properties;
    const auto definition_collections =
        std::set<std::string>{"rooms",     "characters", "interactables", "scenes",
                              "dialogues", "verbs",      "interactions",  "maps"};
    const auto& instances = records("interactableInstances");
    const auto& variable_records = records("variables");
    const auto admit_explicit = [&](const Json& targets) {
        for (const auto& target : targets.array_range()) {
            const auto kind = target.at("kind");
            if (kind == "record") {
                const auto family = target.at("collection").as<std::string>();
                const auto id = target.at("id").as<std::string>();
                if (family == "variables") {
                    if (!variable_records.contains(id) ||
                        variable_records.at(id).at("data").at("type") == "message")
                        throw std::runtime_error("Unavailable focused Lua Variable: " + id);
                    variables.insert(id);
                } else if (definition_collections.contains(family)) {
                    if (records(family).contains(id))
                        definitions.emplace(family, id);
                    else if (family != "interactables" || !instances.contains(id))
                        throw std::runtime_error("Unavailable focused Lua definition: " + family +
                                                 "/" + id);
                    if (family == "interactables" && instances.contains(id))
                        locations.insert(id);
                }
            } else if (kind == "property-value") {
                const auto& owner = target.at("owner");
                const auto family = owner.at("kind").as<std::string>() + "s";
                const auto id = owner.at("id").as<std::string>();
                if (!records(family).contains(id) &&
                    !(family == "interactables" && instances.contains(id)))
                    throw std::runtime_error("Unavailable focused Lua property owner: " + family +
                                             "/" + id);
                properties.emplace(family, id, target.at("propertyId").as<std::string>());
            }
        }
    };
    admit_explicit(semantics.explicit_lua_targets);
    const auto admit = [&](const authoring::SourceAnalysis& analysis, bool compose) {
        for (const auto& query : analysis.focused_queries) {
            const auto& family = query.collection;
            const auto& id = query.id;
            if (query.kind == "variable") {
                if (variable_records.contains(id) &&
                    variable_records.at(id).at("data").at("type") != "message")
                    variables.insert(id);
            } else if (query.kind == "definition") {
                if (definition_collections.contains(family) && records(family).contains(id))
                    definitions.emplace(family, id);
            } else if (query.kind == "location") {
                if (instances.contains(id))
                    locations.insert(id);
            } else if (query.kind == "property") {
                if ((family == "rooms" || family == "characters" || family == "interactables") &&
                    ((family == "interactables" && instances.contains(id)) ||
                     records(family).contains(id)))
                    properties.emplace(family, id, query.property_id);
            } else if (query.kind == "draft" && compose) {
                if (family == "characters" && records(family).contains(id) &&
                    !find_by(semantics.world.at("cast"), "characterId", id).is_null()) {
                    draft_characters.insert(id);
                    definitions.emplace(family, id);
                } else if (family == "interactables" && records(family).contains(id) &&
                           !find_by(semantics.world.at("interactables"), "interactableId", id)
                                .is_null()) {
                    draft_interactables.insert(id);
                    definitions.emplace(family, id);
                }
            }
        }
    };
    std::set<std::pair<std::string, bool>> visited_modules;
    std::function<void(const std::string&, bool)> admit_module = [&](const std::string& id,
                                                                     bool compose) {
        if (!visited_modules.emplace(id, compose).second)
            return;
        const auto& analysis = script_analysis(id);
        admit(analysis, compose);
        for (const auto& ref : analysis.recognized_references)
            if (ref.recognized_by == "noveltea.script-module-import")
                admit_module(ref.id, false);
    };
    if (winner) {
        if (!scripts.contains(winner->module) || winner->export_name.empty())
            throw std::runtime_error("Focused Room resolve handler is missing.");
        const auto& module = scripts.at(winner->module).at("data").at("source");
        result.composition = Json::object(
            {{"moduleId", winner->module},
             {"exportName", winner->export_name},
             {"source",
              module.at("kind") == "inline-lua"
                  ? Json(Json::object({{"kind", "inline"}, {"text", module.at("source")}}))
                  : Json(Json::object(
                        {{"kind", "project-file"},
                         {"logicalPath", "project:/" + module.at("path").as<std::string>()}}))}});
        admit_module(winner->module, true);
        std::set<std::string> modules;
        bool needs_module_scope = false;
        for (const auto& [id, _] : visited_modules) {
            modules.insert(id);
            const auto& analysis = script_analysis(id);
            needs_module_scope |= !analysis.literal_room_hooks.empty();
            needs_module_scope |=
                std::ranges::any_of(analysis.recognized_references, [](const auto& ref) {
                    return ref.recognized_by == "noveltea.script-module-import";
                });
        }
        needs_module_scope |= modules.size() > 1;
        const auto executable_source = [&](const std::string& id) {
            const auto& module = (localized_inline_sources ? *localized_inline_sources : project)
                                     .at("scripts")
                                     .at(id)
                                     .at("data")
                                     .at("source");
            return source(module);
        };
        if (needs_module_scope) {
            // The focused presenter already executes one inline module under
            // its restricted query/draft capability. Materialize exactly the
            // admitted literal module closure into that existing source
            // component. No project bootstrap/on_ready invocation or global
            // ScriptRuntime registry mutation is permitted in this context.
            // Each module receives a private environment, cached exports and
            // the same restricted import table; hook declarations have no
            // lifecycle effect because the Compose winner is already fixed.
            std::string bundle = R"LUA(local __nt_factories, __nt_exports, __nt_loading = {}, {}, {}
local function __nt_import(id)
  if __nt_exports[id] ~= nil then return __nt_exports[id] end
  if __nt_loading[id] then error('Focused Script Module import cycle: '..id) end
  local factory = __nt_factories[id]
  if not factory then error('Focused Script Module not admitted: '..tostring(id)) end
  __nt_loading[id] = true
  local result = table.pack(factory())
  if result.n ~= 1 or type(result[1]) ~= 'table' then error('Script Modules must return exactly one exports table') end
  __nt_exports[id] = result[1]
  __nt_loading[id] = nil
  return result[1]
end
local __nt_hooks = {register=function(kind, hook, selector, module, export)
  if kind ~= 'room' or type(hook) ~= 'string' or type(selector) ~= 'string' or type(module) ~= 'string' or type(export) ~= 'string' then error('Invalid focused Room hook declaration') end
end}
)LUA";
            for (const auto& id : modules) {
                bundle += "__nt_factories[" + json_access::dump(Json(id)) + "] = function()\n";
                bundle += "local import, hooks = __nt_import, __nt_hooks\nlocal _ENV = "
                          "setmetatable({}, {__index = _ENV})\n";
                bundle += executable_source(id) + "\nend\n";
            }
            bundle += "return __nt_import(" + json_access::dump(Json(winner->module)) + ")\n";
            if (bundle.size() > 4 * 1024 * 1024)
                throw std::runtime_error(
                    "Focused Room Resolve module closure exceeds the source limit.");
            result.composition["source"] =
                Json::object({{"kind", "inline"}, {"text", std::move(bundle)}});
        } else if (module.at("kind") == "inline-lua") {
            result.composition["source"]["text"] = executable_source(winner->module);
        }
    }
    // Only sources that can actually execute in a focused Room are admitted.
    // Lifecycle programs, target Room sources, and unrelated bootstrap modules
    // are intentionally not traversed for query capabilities.
    const auto analyze_semantic_source = [&](const auto& self, const Json& value) -> void {
        if (value.is_object()) {
            if (nullable(value, "kind") == "lua-predicate" ||
                nullable(value, "kind") == "lua-expression")
                admit(analyze("focused-room.lua", value.at("source").as<std::string>()), false);
            else
                for (const auto& [_, child] : value.object_range())
                    self(self, child);
        } else if (value.is_array())
            for (const auto& child : value.array_range())
                self(self, child);
    };
    analyze_semantic_source(analyze_semantic_source, semantics.world);
    analyze_semantic_source(analyze_semantic_source, semantics.ui);
    for (const auto& mount : semantics.layout_mounts.array_range()) {
        if (mount.at("layoutId").is_null())
            continue;
        const auto id = mount.at("layoutId").as<std::string>();
        const auto& layout = project.at("layouts").at(id).at("data");
        const auto additional = nullable(layout.at("script"), "additionalDependencies");
        if (additional.contains("targets"))
            admit_explicit(additional.at("targets"));
        const auto& rml = layout.at("rml");
        const auto asset_path = [&](const Json& reference) {
            return project.at("assets")
                .at(ref_id(reference).as<std::string>())
                .at("data")
                .at("source")
                .at("path")
                .as<std::string>();
        };
        const auto& dependencies = layout.at("dependencies");
        std::set<std::string> templates, scripts, visited_rml;
        const Json template_refs =
            dependencies.contains("templates") ? dependencies.at("templates") : Json(Json::array());
        for (const auto& reference : template_refs.array_range())
            templates.insert(asset_path(reference));
        for (const auto& path : dependencies.at("scripts").array_range())
            scripts.insert(path.as<std::string>());
        const auto resolve_reference = [](const std::string& from, const std::string& target) {
            if (target.starts_with("project:/"))
                return target.substr(9);
            if (target.empty() || target.front() == '/' || target.find(':') != target.npos ||
                target.find('\\') != target.npos)
                return std::string{};
            return (std::filesystem::path(from).parent_path() / target)
                .lexically_normal()
                .generic_string();
        };
        // Only declared, reachable templates may contribute executable RML
        // evidence. A template name in <body template=...> is not a path.
        // The reader is already confined to the admitted private source tree.
        std::function<void(const std::string&, const std::string&, unsigned)> visit_rml;
        visit_rml = [&](const std::string& path, const std::string& source_text, unsigned depth) {
            if (visited_rml.contains(path))
                return;
            if (depth > 32 || visited_rml.size() >= 1024)
                throw std::runtime_error("Focused Layout template analysis limit exceeded: " + id);
            visited_rml.insert(path);
            const auto analysis = analyze(path, source_text);
            if (analysis.contains_rml_lua)
                result.executable_rml_layouts.insert(id);
            admit(analysis, false);
            for (const auto& reference : analysis.references) {
                const auto resolved = resolve_reference(path, reference.target);
                if (reference.kind == "script" && scripts.contains(resolved))
                    result.executable_rml_layouts.insert(id);
                else if ((reference.kind == "template-link" || reference.kind == "template-use") &&
                         templates.contains(resolved) && !visited_rml.contains(resolved))
                    visit_rml(resolved, read_pinned_source(resolved), depth + 1);
            }
        };
        const bool inline_rml = rml.at("sourceMode") == "inline";
        const auto rml_path = inline_rml ? "__noveltea_inline_layout_" + id + ".rml"
                                         : asset_path(rml.at("sourceAsset"));
        visit_rml(
            rml_path,
            inline_rml ? rml.at("sourceText").as<std::string>() : read_pinned_source(rml_path), 0);
        admit(analyze(id + ".lua", layout.at("lua").at("sourceText").as<std::string>()), false);
        for (const auto& path : scripts)
            admit(analyze(path, read_pinned_source(path)), false);
    }
    for (const auto& occurrence : semantics.world.at("interactables").array_range()) {
        const auto id = occurrence.at("interactableId").as<std::string>();
        if (!instances.contains(id))
            continue;
        const auto& instance = instances.at(id);
        const auto definition = ref_id(instance.at("definition")).as<std::string>();
        definitions.emplace("interactables", definition);
        locations.insert(id);
        const auto data =
            effective_focused_authoring_record(project, "interactables", definition).at("data");
        const auto application = effective_material(
            data.at("presentation").at("materialApplication"), instance.at("materialApplication"));
        if (!application.is_null())
            for (const auto& [_, parameter] : application.at("parameters").object_range())
                if (parameter.at("source").at("kind") == "property")
                    properties.emplace("interactables", id,
                                       parameter.at("source").at("property").as<std::string>());
    }
    auto& admission = result.admission;
    auto& state = result.query_state;
    admission = Json::object({{"definitions", Json::array()},
                              {"variableIds", variables},
                              {"properties", Json::array()},
                              {"interactableLocationIds", locations},
                              {"compositionDraftCharacterIds", draft_characters},
                              {"compositionDraftInteractableIds", draft_interactables}});
    state = Json::object({{"definitions", Json::array()},
                          {"variables", Json::array()},
                          {"properties", Json::array()},
                          {"interactableLocations", Json::array()}});
    for (const auto& [family, id] : definitions) {
        const Json identity = Json::object({{"collection", family}, {"id", id}});
        admission["definitions"].push_back(identity);
        auto item = identity;
        item["displayName"] = nullable(project.at(family).at(id).at("data"), "displayName");
        state["definitions"].push_back(std::move(item));
    }
    auto state_variables = variables;
    state_variables.insert(semantics.condition_variable_ids.begin(),
                           semantics.condition_variable_ids.end());
    for (const auto& id : state_variables) {
        const auto& data = variable_records.at(id).at("data");
        if (data.at("type") == "message")
            throw std::runtime_error("Message Variable cannot be used as a focused scalar.");
        state["variables"].push_back(
            Json::object({{"id", id}, {"type", data.at("type")}, {"value", data.at("value")}}));
    }
    for (const auto& [family, id, property] : properties) {
        Json identity = Json::object({{"ownerKind", family.substr(0, family.size() - 1)},
                                      {"ownerId", id},
                                      {"propertyId", property}});
        admission["properties"].push_back(identity);
        identity["result"] = focused_room_property_value(project, family, id, property);
        state["properties"].push_back(std::move(identity));
    }
    for (const auto& id : locations)
        state["interactableLocations"].push_back(
            Json::object({{"interactableId", id}, {"location", instances.at(id).at("location")}}));
    return result;
}

Json lower_focused_room_managed_lua(const Json& project, const NativeMessageProjection& messages,
                                    const std::string& locale)
{
    auto result = project;
    if (messages.rewritten_sources.empty())
        return result;
    const bool pseudo = locale == authoring::pseudo_preview_locale;
    const auto physical_locale =
        pseudo ? project.at("localization").at("sourceLocale").as<std::string>() : locale;
    auto language = physical_locale.substr(0, physical_locale.find('-'));
    for (auto& c : language)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    const auto quote = [](std::string_view value) {
        std::string output = "\"";
        for (const auto c : value) {
            const auto byte = static_cast<unsigned char>(c);
            if (c == '\\' || c == '"') {
                output += '\\';
                output += c;
            } else if (byte < 32 || byte == 127) {
                char escaped[5]{};
                std::snprintf(escaped, sizeof(escaped), "\\%03u", static_cast<unsigned>(byte));
                output += escaped;
            } else
                output += c;
        }
        output += '"';
        return output;
    };
    const auto text = [&](const Json& value) {
        auto authored = value.as<std::string>();
        return quote(pseudo ? authoring::pseudo_localize_text(authored).text : authored);
    };
    const auto pattern = [&](const auto& self, const Json& nodes, std::size_t index,
                             unsigned depth) -> std::string {
        if (depth > 64)
            throw std::runtime_error("Focused Lua Message pattern is too deeply nested.");
        const auto& node = nodes.at(index);
        if (node.at("kind") == "text")
            return "{kind=\"text\",text=" + text(node.at("text")) + "}";
        std::string output = "{kind=" + quote(node.at("kind").as<std::string>()) +
                             ",argument=" + quote(node.at("argument").as<std::string>()) +
                             ",cases={";
        for (const auto& branch : node.at("cases").array_range())
            output += "[" + quote(branch.at("key").as<std::string>()) +
                      "]=" + self(self, nodes, branch.at("node").as<std::size_t>(), depth + 1) +
                      ",";
        return output + "}}";
    };
    std::map<std::uint32_t, const Json*> entries;
    for (const auto& entry : messages.source_entries.array_range())
        entries[entry.at("messageId").as<std::uint32_t>()] = &entry;
    if (!pseudo && messages.translated_entries.contains(physical_locale))
        for (const auto& entry : messages.translated_entries.at(physical_locale).array_range())
            entries[entry.at("messageId").as<std::uint32_t>()] = &entry;
    // Match the existing focused-only realization contract. Do not install
    // this shim in ordinary live Layout or static CLI execution.
    constexpr std::string_view realize = R"LUA(
local function __noveltea_plural(v)local n=math.abs(tonumber(v) or 0);local i=math.floor(n);local int=n==i;local m10=i%10;local m100=i%100;local l=__noveltea_lang;
if l=='zh' or l=='ja' or l=='ko' or l=='th' or l=='vi' or l=='id' or l=='ms' then return 'other' end;
if l=='ar' then if n==0 then return 'zero' elseif n==1 then return 'one' elseif n==2 then return 'two' elseif n%100>=3 and n%100<=10 then return 'few' elseif n%100>=11 and n%100<=99 then return 'many' else return 'other' end end;
if l=='ru' or l=='uk' or l=='be' then if not int then return 'other' elseif m10==1 and m100~=11 then return 'one' elseif m10>=2 and m10<=4 and (m100<12 or m100>14) then return 'few' else return 'many' end end;
if l=='pl' then if not int then return 'other' elseif i==1 then return 'one' elseif m10>=2 and m10<=4 and (m100<12 or m100>14) then return 'few' else return 'many' end end;
if l=='cs' or l=='sk' then if not int then return 'many' elseif i==1 then return 'one' elseif i>=2 and i<=4 then return 'few' else return 'other' end end;
if l=='sl' then if not int then return 'few' elseif m100==1 then return 'one' elseif m100==2 then return 'two' elseif m100==3 or m100==4 then return 'few' else return 'other' end end;
if l=='lt' then if int and m10==1 and (m100<11 or m100>19) then return 'one' elseif int and m10>=2 and m10<=9 and (m100<11 or m100>19) then return 'few' elseif not int then return 'many' else return 'other' end end;
if l=='ro' then if int and i==1 then return 'one' elseif not int or n==0 or (m100>=2 and m100<=19) then return 'few' else return 'other' end end;
if l=='he' then if int and i==1 then return 'one' elseif int and i==2 then return 'two' else return 'other' end end;
if l=='fr' or l=='pt' then return int and (i==0 or i==1) and 'one' or 'other' end;return int and i==1 and 'one' or 'other' end;
local function __noveltea_interp(text,args)local a=text:gsub('{{','\1'):gsub('}}','\2');a=a:gsub('{([%a_][%w_-]*)}',function(k)local v=args[k];if v==nil then error('Managed Message argument is missing: '..k) end;return tostring(v) end);return a:gsub('\1','{'):gsub('\2','}') end;
local function __noveltea_realize(node,args)while node.kind~='text' do local v=args[node.argument];if v==nil then error('Managed Message selector argument is missing: '..node.argument) end;local key=node.kind=='plural' and __noveltea_plural(v) or tostring(v);node=node.cases[key] or node.cases.other;if node==nil then error('Managed Message selector has no fallback') end end;return __noveltea_interp(node.text,args) end;
local __noveltea_Text=Text;local Text=setmetatable({},{__index=__noveltea_Text});Text.__message=function(id,args)local message=__noveltea_messages[id];if message==nil then error('Managed Message could not be realized') end;args=args or {};return message.pattern and __noveltea_realize(message.pattern,args) or __noveltea_interp(message.text,args) end;
)LUA";
    for (const auto& [path, rewritten] : messages.rewritten_sources.object_range()) {
        std::string prelude = "local __noveltea_messages={";
        for (const auto& number : messages.managed_lua_source_ids.at(path).array_range()) {
            const auto id = number.as<std::uint32_t>();
            const auto& entry = *entries.at(id);
            prelude += "[" + std::to_string(id) + "]={text=" + text(entry.at("value"));
            if (entry.contains("pattern")) {
                const auto& graph = entry.at("pattern");
                prelude += ",pattern=" + pattern(pattern, graph.at("nodes"),
                                                 graph.at("root").as<std::size_t>(), 0);
            }
            prelude += "},";
        }
        prelude += "};local __noveltea_lang=" + quote(language) + ";";
        // Keep the prelude on one line so native source location diagnostics
        // still point to the original author's line numbers.
        for (const auto c : realize)
            if (c != '\n' && c != '\r')
                prelude += c;
        jsoncons::jsonpointer::replace(result, path, prelude + rewritten.as<std::string>());
    }
    return result;
}
} // namespace noveltea::cli
