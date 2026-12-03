#include "internal.hpp"

#include "noveltea/core/spatial_stage.hpp"

#include <limits>
#include <memory>

namespace noveltea::core::compiled::wire::detail {
namespace {
using Json = nlohmann::json;

const Json* field(const Json& value, std::string_view key)
{
    const auto it = value.find(key);
    return it == value.end() ? nullptr : &*it;
}

float number(Decoder& decoder, const Json& value, const std::string& path)
{
    const auto parsed = decoder.finite_number(value, path);
    if (!parsed)
        return 0;
    if (std::abs(*parsed) > std::numeric_limits<float>::max()) {
        decoder.error(k_code_number, "Number is outside the spatial float range.", path);
        return 0;
    }
    return static_cast<float>(*parsed);
}

float number_field(Decoder& decoder, const Json& value, const std::string& path,
                   std::string_view key, float fallback)
{
    const auto* item = field(value, key);
    return item ? number(decoder, *item, pointer_child(path, key)) : fallback;
}

bool boolean_field(Decoder& decoder, const Json& value, const std::string& path,
                   std::string_view key, bool fallback)
{
    const auto* item = field(value, key);
    return item ? decoder.boolean(*item, pointer_child(path, key)).value_or(fallback) : fallback;
}

Vec3 vector3(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!value.is_array() || value.size() != 3) {
        decoder.error(k_code_type, "Expected three spatial coordinates.", path);
        return {};
    }
    return {number(decoder, value[0], pointer_index(path, 0)),
            number(decoder, value[1], pointer_index(path, 1)),
            number(decoder, value[2], pointer_index(path, 2))};
}

Rect rectangle(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!decoder.object(value, path, {"x", "y", "width", "height"}))
        return {};
    auto component = [&](std::string_view key) {
        const auto* item = decoder.member(value, key, path);
        return item ? number(decoder, *item, pointer_child(path, key)) : 0.0f;
    };
    return {component("x"), component("y"), component("width"), component("height")};
}

template<class Id>
std::optional<Id> reference_field(Decoder& decoder, const Json& value, const std::string& path,
                                  std::string_view key, std::string_view kind,
                                  bool required = false)
{
    const auto* item = required ? decoder.member(value, key, path) : field(value, key);
    return item ? decode_reference<Id>(decoder, *item, pointer_child(path, key), kind)
                : std::nullopt;
}

std::optional<MaterialApplication> material(Decoder& decoder, const Json& value,
                                            const std::string& path)
{
    const auto* item = field(value, "materialApplication");
    return item ? decode_material_application(decoder, *item,
                                              pointer_child(path, "materialApplication"))
                : std::nullopt;
}

Transform transform(Decoder& decoder, const Json& value, const std::string& path)
{
    Transform result;
    if (!decoder.object(value, path, {"position", "rotationDeg", "scale", "pivot", "billboard"}))
        return result;
    if (const auto* item = field(value, "position"))
        result.position = vector3(decoder, *item, pointer_child(path, "position"));
    if (const auto* item = field(value, "rotationDeg"))
        result.rotation =
            euler_yxz_degrees(vector3(decoder, *item, pointer_child(path, "rotationDeg")));
    if (const auto* item = field(value, "scale"))
        result.scale = vector3(decoder, *item, pointer_child(path, "scale"));
    if (const auto* item = field(value, "pivot"))
        result.pivot = vector3(decoder, *item, pointer_child(path, "pivot"));
    if (const auto* item = field(value, "billboard"))
        result.billboard = decoder
                               .enumeration<Billboard>(*item, pointer_child(path, "billboard"),
                                                       {{"none", Billboard::None},
                                                        {"y-axis", Billboard::YAxis},
                                                        {"full", Billboard::Full}})
                               .value_or(Billboard::None);
    return result;
}

std::optional<Camera> camera(Decoder& decoder, const Json& value, const std::string& path)
{
    const auto* projection = decoder.member(value, "projection", path);
    const auto kind =
        projection ? decoder.string(*projection, pointer_child(path, "projection")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "canvas-2d") {
        if (!decoder.object(value, path,
                            {"projection", "referenceSize", "zoom", "parallaxReferenceDistance"}))
            return std::nullopt;
        Canvas2D result;
        if (const auto* size = field(value, "referenceSize")) {
            const auto size_path = pointer_child(path, "referenceSize");
            if (!size->is_array() || size->size() != 2)
                decoder.error(k_code_type, "Expected two reference dimensions.", size_path);
            else
                result.reference_size = {number(decoder, (*size)[0], pointer_index(size_path, 0)),
                                         number(decoder, (*size)[1], pointer_index(size_path, 1))};
        }
        result.zoom = number_field(decoder, value, path, "zoom", result.zoom);
        result.parallax_reference_distance = number_field(
            decoder, value, path, "parallaxReferenceDistance", result.parallax_reference_distance);
        return Camera{result};
    }
    if (*kind == "orthographic-3d") {
        if (!decoder.object(value, path, {"projection", "verticalSize", "near", "far"}))
            return std::nullopt;
        Orthographic3D result;
        result.vertical_size =
            number_field(decoder, value, path, "verticalSize", result.vertical_size);
        result.near_clip = number_field(decoder, value, path, "near", result.near_clip);
        result.far_clip = number_field(decoder, value, path, "far", result.far_clip);
        return Camera{result};
    }
    if (*kind == "perspective-3d") {
        if (!decoder.object(value, path, {"projection", "fovDeg", "near", "far"}))
            return std::nullopt;
        Perspective3D result;
        result.vertical_fov_degrees =
            number_field(decoder, value, path, "fovDeg", result.vertical_fov_degrees);
        result.near_clip = number_field(decoder, value, path, "near", result.near_clip);
        result.far_clip = number_field(decoder, value, path, "far", result.far_clip);
        return Camera{result};
    }
    decoder.error(k_code_variant, "Unknown spatial Camera projection.", path);
    return std::nullopt;
}

std::optional<ResolvedHotspotTarget> target(Decoder& decoder, const Json& value,
                                            const std::string& path)
{
    const auto* kind_value = decoder.member(value, "kind", path);
    const auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(path, "kind")) : std::nullopt;
    const auto room = reference_field<RoomId>(decoder, value, path, "room", "room", true);
    if (!kind || !room)
        return std::nullopt;
    if (*kind == "feature") {
        if (!decoder.object(value, path, {"kind", "room", "feature"}))
            return std::nullopt;
        const auto* id = decoder.member(value, "feature", path);
        const auto feature =
            id ? decoder.id<FeatureId>(*id, pointer_child(path, "feature")) : std::nullopt;
        if (feature)
            return ResolvedHotspotTarget{
                InteractionSubject{FeatureInteractionSubject{RoomFeatureRef{*room, *feature}}}};
    } else if (*kind == "exit") {
        if (!decoder.object(value, path, {"kind", "room", "exit"}))
            return std::nullopt;
        const auto* id = decoder.member(value, "exit", path);
        const auto exit =
            id ? decoder.id<RoomExitId>(*id, pointer_child(path, "exit")) : std::nullopt;
        if (exit)
            return ResolvedHotspotTarget{RoomExitRef{*room, *exit}};
    } else {
        decoder.error(k_code_variant, "Unknown spatial Input Region target.", path);
    }
    return std::nullopt;
}

std::vector<StageNode> nodes(Decoder&, const Json&, const std::string&, std::size_t, std::size_t&);

std::optional<StageNode> node(Decoder& decoder, const Json& value, const std::string& path,
                              std::size_t depth, std::size_t& count)
{
    if (!decoder.object(value, path,
                        {"id", "transform", "visible", "bounds", "zpos", "zzoom", "flatten",
                         "gridMesh", "flattenMaterialApplication", "visual", "materialApplication",
                         "mesh", "camera", "inputRegion", "layoutSurface", "composition",
                         "children"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", path);
    auto id =
        id_value ? decoder.id<StageNodeId>(*id_value, pointer_child(path, "id")) : std::nullopt;
    if (!id)
        return std::nullopt;
    StageNode result{*id};
    if (const auto* item = field(value, "transform"))
        result.transform = transform(decoder, *item, pointer_child(path, "transform"));
    result.visible = boolean_field(decoder, value, path, "visible", true);
    result.canvas.zpos = number_field(decoder, value, path, "zpos", 0);
    result.canvas.zzoom = boolean_field(decoder, value, path, "zzoom", true);
    result.flatten = boolean_field(decoder, value, path, "flatten", false);
    if (const auto* item = field(value, "gridMesh")) {
        const auto p = pointer_child(path, "gridMesh");
        if (decoder.object(*item, p, {"columns", "rows"})) {
            const auto dimension = [&](std::string_view key) -> std::uint16_t {
                const auto* entry = decoder.member(*item, key, p);
                return entry ? decoder.integer<std::uint16_t>(*entry, pointer_child(p, key), true)
                                   .value_or(0)
                             : 0;
            };
            result.grid_mesh = CanvasGridMesh{dimension("columns"), dimension("rows")};
        }
    }
    if (const auto* item = field(value, "flattenMaterialApplication"))
        result.flatten_material = decode_material_application(
            decoder, *item, pointer_child(path, "flattenMaterialApplication"));
    if (const auto* item = field(value, "bounds"))
        result.canvas_bounds = rectangle(decoder, *item, pointer_child(path, "bounds"));
    result.composition =
        reference_field<CompositionId>(decoder, value, path, "composition", "composition");
    if (field(value, "visual") || field(value, "materialApplication")) {
        core::Visual visual;
        if (const auto* item = field(value, "visual"))
            visual.source = decode_visual(decoder, *item, pointer_child(path, "visual"));
        visual.material = material(decoder, value, path);
        if (result.canvas_bounds)
            visual.bounds = *result.canvas_bounds;
        result.attachments.emplace_back(std::move(visual));
    }
    std::optional<Mesh> mesh;
    if (const auto* item = field(value, "mesh")) {
        const auto p = pointer_child(path, "mesh");
        if (decoder.object(
                *item, p, {"primitive", "size", "texture", "materialApplication", "transparent"})) {
            const auto* primitive = decoder.member(*item, "primitive", p);
            auto kind = primitive
                            ? decoder.enumeration<MeshPrimitive>(
                                  *primitive, pointer_child(p, "primitive"),
                                  {{"box", MeshPrimitive::Box}, {"plane", MeshPrimitive::Plane}})
                            : std::nullopt;
            if (kind) {
                mesh = Mesh{*kind};
                mesh->texture = reference_field<AssetId>(decoder, *item, p, "texture", "asset");
                mesh->material = material(decoder, *item, p);
                mesh->transparent = boolean_field(decoder, *item, p, "transparent", false);
                if (const auto* size = field(*item, "size"))
                    mesh->size = vector3(decoder, *size, pointer_child(p, "size"));
                result.attachments.emplace_back(*mesh);
            }
        }
    }
    if (const auto* item = field(value, "camera"))
        if (auto decoded = camera(decoder, *item, pointer_child(path, "camera")))
            result.attachments.emplace_back(*decoded);
    if (const auto* item = field(value, "inputRegion")) {
        const auto p = pointer_child(path, "inputRegion");
        if (decoder.object(*item, p,
                           {"shape", "rect", "minimum", "maximum", "alphaMask", "alphaThreshold",
                            "sampleVisualAlpha", "target"})) {
            const auto* shape_value = decoder.member(*item, "shape", p);
            const auto shape = shape_value ? decoder.string(*shape_value, pointer_child(p, "shape"))
                                           : std::nullopt;
            InputRegion region{InputRegionId::create(id->text()).value(), Rect{0, 0, 1, 1}};
            if (shape == "bounds") {
                if (mesh && mesh->primitive == MeshPrimitive::Box)
                    region.shape =
                        InputBox{{-mesh->size.x / 2, -mesh->size.y / 2, -mesh->size.z / 2},
                                 {mesh->size.x / 2, mesh->size.y / 2, mesh->size.z / 2}};
                else if (mesh)
                    region.shape =
                        Rect{-mesh->size.x / 2, -mesh->size.y / 2, mesh->size.x, mesh->size.y};
                else if (result.canvas_bounds)
                    region.shape = *result.canvas_bounds;
            } else if (shape == "rect") {
                if (const auto* rect = decoder.member(*item, "rect", p))
                    region.shape = rectangle(decoder, *rect, pointer_child(p, "rect"));
            } else if (shape == "box") {
                const auto* minimum = decoder.member(*item, "minimum", p);
                const auto* maximum = decoder.member(*item, "maximum", p);
                if (minimum && maximum)
                    region.shape =
                        InputBox{vector3(decoder, *minimum, pointer_child(p, "minimum")),
                                 vector3(decoder, *maximum, pointer_child(p, "maximum"))};
            } else {
                decoder.error(k_code_variant, "Unknown spatial Input Region shape.", p);
            }
            if ((shape != "rect" && field(*item, "rect")) ||
                (shape != "box" && (field(*item, "minimum") || field(*item, "maximum"))))
                decoder.error(k_code_variant, "Input Region geometry does not match its shape.", p);
            region.alpha_mask = reference_field<AssetId>(decoder, *item, p, "alphaMask", "asset");
            region.alpha_threshold = number_field(decoder, *item, p, "alphaThreshold", 0.5f);
            region.sample_visual_alpha =
                boolean_field(decoder, *item, p, "sampleVisualAlpha", false);
            if (const auto* entry = field(*item, "target"))
                region.target = target(decoder, *entry, pointer_child(p, "target"));
            result.attachments.emplace_back(std::move(region));
        }
    }
    if (const auto* item = field(value, "layoutSurface")) {
        const auto p = pointer_child(path, "layoutSurface");
        if (decoder.object(*item, p, {"layout", "surface", "materialApplication"})) {
            auto layout = reference_field<LayoutId>(decoder, *item, p, "layout", "layout", true);
            const auto* surface_value = decoder.member(*item, "surface", p);
            auto surface = surface_value ? decoder.id<RenderSurfaceId>(*surface_value,
                                                                       pointer_child(p, "surface"))
                                         : std::nullopt;
            if (layout && surface)
                result.attachments.emplace_back(
                    LayoutSurface{*layout, *surface, material(decoder, *item, p)});
        }
    }
    if (const auto* item = field(value, "children"))
        result.children = nodes(decoder, *item, pointer_child(path, "children"), depth + 1, count);
    return result;
}

std::vector<StageNode> nodes(Decoder& decoder, const Json& value, const std::string& path,
                             std::size_t depth, std::size_t& count)
{
    if (!value.is_array() || (!value.empty() && depth >= max_stage_node_depth) ||
        value.size() > max_expanded_stage_nodes - count) {
        decoder.error(k_code_type, "Spatial node array exceeds its bounded hierarchy.", path);
        return {};
    }
    count += value.size();
    auto result =
        decoder.array<StageNode>(value, path, [&](const Json& child, const std::string& p) {
            return node(decoder, child, p, depth, count);
        });
    return result.value_or(std::vector<StageNode>{});
}

std::optional<StageNodePath> node_path(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!value.is_array() || value.empty() || value.size() > max_stage_node_depth) {
        decoder.error(k_code_type, "Expected a bounded, nonempty Stage Node path.", path);
        return std::nullopt;
    }
    return decoder.array<StageNodeId>(value, path, [&](const Json& item, const std::string& p) {
        return decoder.id<StageNodeId>(item, p);
    });
}

std::optional<StageOutput> output(Decoder& decoder, const Json& value, const std::string& path)
{
    if (!decoder.object(value, path, {"camera", "target"}))
        return std::nullopt;
    const auto* camera_value = decoder.member(value, "camera", path);
    const auto* target_value = decoder.member(value, "target", path);
    if (!camera_value || !target_value)
        return std::nullopt;
    const auto cp = pointer_child(path, "camera");
    if (!decoder.object(*camera_value, cp, {"compositionInstances", "terminal"}))
        return std::nullopt;
    const auto* instances = decoder.member(*camera_value, "compositionInstances", cp);
    const auto* terminal = decoder.member(*camera_value, "terminal", cp);
    if (!instances || !terminal)
        return std::nullopt;
    if (!instances->is_array() || instances->size() > max_composition_depth) {
        decoder.error(k_code_type, "Composition instance address exceeds its limit.", cp);
        return std::nullopt;
    }
    auto segments = decoder.array<StageNodePath>(
        *instances, pointer_child(cp, "compositionInstances"),
        [&](const Json& item, const std::string& p) { return node_path(decoder, item, p); });
    auto last = node_path(decoder, *terminal, pointer_child(cp, "terminal"));
    if (!segments || !last)
        return std::nullopt;
    StageNodeAddress address{std::move(*segments), std::move(*last)};
    const auto tp = pointer_child(path, "target");
    const auto* kind_value = decoder.member(*target_value, "kind", tp);
    auto kind = kind_value ? decoder.string(*kind_value, pointer_child(tp, "kind")) : std::nullopt;
    if (kind == "viewport") {
        if (!decoder.object(*target_value, tp, {"kind", "bounds", "admitsInput", "visible"}))
            return std::nullopt;
        ViewportOutput viewport;
        if (const auto* bounds = field(*target_value, "bounds"))
            viewport.bounds = rectangle(decoder, *bounds, pointer_child(tp, "bounds"));
        viewport.admits_input = boolean_field(decoder, *target_value, tp, "admitsInput", true);
        viewport.visible = boolean_field(decoder, *target_value, tp, "visible", true);
        return StageOutput{std::move(address), viewport};
    }
    if (kind == "surface") {
        if (!decoder.object(*target_value, tp, {"kind", "surface"}))
            return std::nullopt;
        const auto* surface_value = decoder.member(*target_value, "surface", tp);
        auto surface = surface_value ? decoder.id<RenderSurfaceId>(*surface_value,
                                                                   pointer_child(tp, "surface"))
                                     : std::nullopt;
        if (surface)
            return StageOutput{std::move(address), *surface};
        return std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Stage output target.", tp);
    return std::nullopt;
}

} // namespace

Transform decode_spatial_transform(Decoder& decoder, const Json& value, const std::string& path)
{
    return transform(decoder, value, path);
}

std::shared_ptr<const SpatialDefinitions> decode_spatial_definitions(Decoder& decoder,
                                                                     const Json& document)
{
    if (!field(document, "stages") && !field(document, "compositions") &&
        !field(document, "roomStageMounts"))
        return {};
    auto definitions = std::make_shared<SpatialDefinitions>();
    if (const auto* values = field(document, "stages")) {
        auto stages = decoder.array<Stage>(
            *values, "/stages",
            [&](const Json& value, const std::string& path) -> std::optional<Stage> {
                if (!decoder.object(value, path, {"id", "space", "nodes", "outputs"}))
                    return std::nullopt;
                const auto* id_value = decoder.member(value, "id", path);
                const auto* space_value = decoder.member(value, "space", path);
                const auto* node_values = decoder.member(value, "nodes", path);
                auto id = id_value ? decoder.id<StageId>(*id_value, pointer_child(path, "id"))
                                   : std::nullopt;
                auto space = space_value ? decoder.enumeration<StageSpace>(
                                               *space_value, pointer_child(path, "space"),
                                               {{"canvas-2d", StageSpace::Canvas2D},
                                                {"world-3d", StageSpace::World3D}})
                                         : std::nullopt;
                if (!id || !space || !node_values)
                    return std::nullopt;
                std::size_t count = 0;
                Stage stage{*id,
                            *space,
                            nodes(decoder, *node_values, pointer_child(path, "nodes"), 0, count),
                            {}};
                if (const auto* outputs = field(value, "outputs")) {
                    auto decoded =
                        decoder.array<StageOutput>(*outputs, pointer_child(path, "outputs"),
                                                   [&](const Json& item, const std::string& p) {
                                                       return output(decoder, item, p);
                                                   });
                    if (decoded)
                        stage.outputs = std::move(*decoded);
                } else {
                    // The compact authoring form defaults a single direct Camera
                    // to a full viewport. Multiple Cameras require explicit outputs.
                    for (const auto& root : stage.nodes)
                        if (std::ranges::any_of(root.attachments, [](const auto& attachment) {
                                return std::holds_alternative<Camera>(attachment);
                            }))
                            stage.outputs.push_back({{{}, {root.id}}, ViewportOutput{}});
                    if (stage.outputs.size() > 1)
                        decoder.error(k_code_variant, "Multiple Cameras require explicit outputs.",
                                      path);
                }
                return stage;
            });
        if (stages)
            for (auto& stage : *stages)
                if (!definitions->stages.emplace(stage.id, std::move(stage)).second)
                    decoder.error(k_code_duplicate, "Duplicate Stage ID.", "/stages");
    }
    if (const auto* values = field(document, "compositions")) {
        auto compositions = decoder.array<Composition>(
            *values, "/compositions",
            [&](const Json& value, const std::string& path) -> std::optional<Composition> {
                if (!decoder.object(value, path, {"id", "nodes"}))
                    return std::nullopt;
                const auto* id_value = decoder.member(value, "id", path);
                const auto* node_values = decoder.member(value, "nodes", path);
                auto id = id_value ? decoder.id<CompositionId>(*id_value, pointer_child(path, "id"))
                                   : std::nullopt;
                if (!id || !node_values)
                    return std::nullopt;
                std::size_t count = 0;
                return Composition{
                    *id, nodes(decoder, *node_values, pointer_child(path, "nodes"), 0, count)};
            });
        if (compositions)
            for (auto& composition : *compositions)
                if (!definitions->compositions.emplace(composition.id, std::move(composition))
                         .second)
                    decoder.error(k_code_duplicate, "Duplicate Composition ID.", "/compositions");
    }
    if (const auto* values = field(document, "roomStageMounts")) {
        if (!values->is_object())
            decoder.error(k_code_type, "Expected Room mount mapping.", "/roomStageMounts");
        else
            for (const auto& [key, value] : values->items()) {
                const auto path = pointer_child("/roomStageMounts", key);
                auto room = decoder.id<RoomId>(key, path);
                auto mounts = decoder.array<RoomStageMount>(
                    value, path,
                    [&](const Json& item, const std::string& p) -> std::optional<RoomStageMount> {
                        if (!decoder.object(item, p, {"slotId", "stage"}))
                            return std::nullopt;
                        const auto* slot_value = decoder.member(item, "slotId", p);
                        auto slot = slot_value ? decoder.id<StageMountSlotId>(
                                                     *slot_value, pointer_child(p, "slotId"))
                                               : std::nullopt;
                        auto stage =
                            reference_field<StageId>(decoder, item, p, "stage", "stage", true);
                        if (!slot || !stage)
                            return std::nullopt;
                        return RoomStageMount{*slot, *stage};
                    });
                if (room && mounts)
                    definitions->room_mounts.emplace(*room, std::move(*mounts));
            }
    }
    return definitions;
}

} // namespace noveltea::core::compiled::wire::detail
