#include "noveltea/presentation/room_stage_projection.hpp"

#include <algorithm>
#include <charconv>
#include <type_traits>

namespace noveltea::core {
namespace {

template<class Id> Id identifier(std::string value) { return Id::create(std::move(value)).value(); }

// Length-prefix every semantic component so different compound keys cannot alias.
template<class... Ids> std::string qualified(std::string kind, const Ids&... ids)
{
    ((kind += "-" + std::to_string(ids.text().size()) + "-" + ids.text()), ...);
    return kind;
}

StageNode make_node(std::string name, PresentationPlane plane = PresentationPlane::WorldContent,
                    std::int32_t order = 0, bool visible = true)
{
    return {.id = identifier<StageNodeId>(std::move(name)),
            .canvas = {.plane = plane, .painter_order = order},
            .attachments = {},
            .composition = std::nullopt,
            .children = {},
            .visible = visible,
            .canvas_bounds = std::nullopt};
}

Rect canvas_rect(compiled::NormalizedRect bounds, Size size)
{
    return {static_cast<float>(bounds.x * size.width), static_cast<float>(bounds.y * size.height),
            static_cast<float>(bounds.width * size.width),
            static_cast<float>(bounds.height * size.height)};
}

std::optional<Color> parse_color(std::string_view text)
{
    if ((text.size() != 7 && text.size() != 9) || text.front() != '#')
        return std::nullopt;
    unsigned rgba = 0;
    const auto result = std::from_chars(text.data() + 1, text.data() + text.size(), rgba, 16);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
        return std::nullopt;
    if (text.size() == 7)
        rgba = (rgba << 8) | 255;
    return Color::from_rgba8(rgba >> 24, (rgba >> 16) & 255, (rgba >> 8) & 255, rgba & 255);
}

std::optional<compiled::Visual> image(const std::optional<AssetId>& asset)
{
    return asset ? std::optional<compiled::Visual>{compiled::ImageVisual{*asset}} : std::nullopt;
}

Size visual_size(const CompiledProject& project, const std::optional<compiled::Visual>& visual,
                 Size fallback)
{
    if (!visual)
        return fallback;
    if (const auto* still = std::get_if<compiled::ImageVisual>(&*visual)) {
        if (const auto* asset = project.find_asset(still->image);
            asset && asset->width && asset->height)
            return {static_cast<float>(*asset->width), static_cast<float>(*asset->height)};
    } else if (const auto* animation =
                   project.find_animation(std::get<compiled::AnimationVisual>(*visual).animation)) {
        return {static_cast<float>(animation->canvas.width),
                static_cast<float>(animation->canvas.height)};
    }
    return fallback;
}

std::optional<compiled::MaterialApplication>
material(const CompiledProject& project, const std::optional<MaterialId>& id,
         const std::vector<compiled::MaterialApplicationParameterOverride>& parameters,
         const std::vector<PresentationMaterialTextureOverride>& textures)
{
    if (!id)
        return std::nullopt;
    compiled::MaterialApplication result{*id, parameters, {}};
    for (const auto& texture : textures) {
        for (const auto& asset : project.assets()) {
            if (texture.source == "project:/" + asset.path) {
                result.textures.push_back({texture.name, asset.id});
                break;
            }
        }
    }
    return result;
}

void visual(StageNode& node, std::optional<compiled::Visual> source,
            std::optional<compiled::MaterialApplication> application, Rect bounds,
            std::optional<Color> color = std::nullopt)
{
    if (source || application || color)
        node.attachments.emplace_back(
            Visual{std::move(source), std::move(application), true, color, bounds});
}

std::string actor_id(const ActorPresentationKey& key)
{
    return std::visit(
        [](const auto& k) {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, CharacterActorKey>)
                return qualified("character", k.character);
            else if constexpr (std::is_same_v<T, RoomCastActorKey>)
                return qualified("cast", k.room, k.entry);
            else if constexpr (std::is_same_v<T, SceneActorKey>)
                return qualified("scene-actor", k.owner.scene, k.slot) + "-" +
                       std::to_string(k.owner.invocation.number());
            else
                return qualified("scoped-actor", k.instance);
        },
        key);
}

std::string interactable_id(const PresentationInteractable& entry)
{
    if (!entry.occurrence)
        return qualified("interactable-placement", entry.interactable,
                         entry.placement.placement_id);
    return std::visit(
        [&](const auto& occurrence) {
            using T = std::decay_t<decltype(occurrence)>;
            if constexpr (std::is_same_v<T, RoomInteractableEntryId>)
                return qualified("interactable-entry", occurrence);
            else if constexpr (std::is_same_v<T, DynamicRoomInteractableOccurrenceId>)
                return qualified("interactable-dynamic", occurrence.interactable);
            else
                return qualified("interactable-fallback", occurrence.interactable);
        },
        *entry.occurrence);
}

std::string prop_id(const PresentationPropKey& key)
{
    return std::visit(
        [](const auto& k) {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, RoomPropPresentationKey>)
                return qualified("prop", k.room, k.prop);
            else
                return qualified("scoped-prop", k.instance);
        },
        key);
}

template<class Key> const Key& authored_key(const Key& key, const std::map<Key, Key>* origins)
{
    if (origins) {
        const auto found = origins->find(key);
        if (found != origins->end())
            return found->second;
    }
    return key;
}

void add_region(StageNode& node, const HotspotId& id, const compiled::RectHotspotShape* rect,
                Rect owner_bounds, std::int32_t order, bool admits_input,
                const std::optional<AssetId>& mask = std::nullopt)
{
    Rect bounds = owner_bounds;
    if (rect) {
        bounds = canvas_rect(rect->bounds, {owner_bounds.width, owner_bounds.height});
        bounds.x += owner_bounds.x;
        bounds.y += owner_bounds.y;
    }
    node.attachments.emplace_back(InputRegion{identifier<InputRegionId>(id.text()), bounds, mask,
                                              0.5f, !rect, admits_input, order});
}

Stage lower_room(const CompiledProject& project, const runtime::RuntimeWorld& world,
                 const RoomStageSource& room, bool exploration)
{
    const auto& source = room.presentation;
    const auto& reference = project.settings().display.reference_resolution;
    const compiled::WorldPresentationSpace fallback{
        .size = {static_cast<double>(reference.width), static_cast<double>(reference.height)},
        .bounds = std::nullopt,
        .edge_policy = compiled::WorldPresentationEdgePolicy::Contain,
        .default_view = {{reference.width * 0.5, reference.height * 0.5}, 1, 0},
        .views = {}};
    const auto& space = source.camera     ? source.camera->space
                        : room.definition ? room.definition->presentation_space
                                          : fallback;
    const auto& view = source.camera ? source.camera->view : space.default_view;
    const Size size{static_cast<float>(space.size.x), static_cast<float>(space.size.y)};
    const Rect full{0, 0, size.width, size.height};
    const auto* scene = std::get_if<ScenePresentationOwner>(&room.owner);
    const auto stage_id = room.room ? qualified("room", *room.room)
                          : scene   ? qualified("scene", scene->scene)
                                    : "session-canvas";
    Stage stage{identifier<StageId>(stage_id), StageSpace::Canvas2D, {}, {}};
    auto camera = make_node("camera");
    camera.transform.position = {static_cast<float>(view.center.x),
                                 static_cast<float>(view.center.y), 0};
    camera.transform.rotation =
        euler_yxz_degrees({0, 0, static_cast<float>(view.rotation_degrees)});
    camera.attachments.emplace_back(Camera{Canvas2D{size, static_cast<float>(view.zoom)}});
    stage.outputs.push_back(
        {{{}, {camera.id}},
         ViewportOutput{.admits_input = exploration, .visible = room.output_visible}});
    stage.nodes.push_back(std::move(camera));

    auto background = make_node("background", PresentationPlane::WorldBackground);
    Rect background_bounds = full;
    if (source.background) {
        const auto& value = *source.background;
        if (value.color)
            visual(background, {}, {}, full, parse_color(*value.color));
        const auto raster = image(value.asset);
        const auto dimensions = visual_size(project, raster, size);
        if (value.fit == compiled::BackgroundFit::Contain) {
            const float scale =
                std::min(size.width / dimensions.width, size.height / dimensions.height);
            background_bounds.width = dimensions.width * scale;
            background_bounds.height = dimensions.height * scale;
        } else if (value.fit == compiled::BackgroundFit::Center) {
            background_bounds.width = dimensions.width;
            background_bounds.height = dimensions.height;
        }
        background_bounds.x = (size.width - background_bounds.width) / 2;
        background_bounds.y = (size.height - background_bounds.height) / 2;
        visual(background, raster,
               material(project, value.material, value.material_parameters,
                        value.material_texture_overrides),
               background_bounds);
    }
    if (room.definition)
        for (const auto& hotspot : room.definition->hotspots) {
            const auto resolved = std::ranges::find_if(source.hotspots, [&](const auto& entry) {
                const auto* ref = std::get_if<compiled::RoomHotspotRef>(&entry.ref);
                return ref && ref->hotspot_id == hotspot.id;
            });
            add_region(background, hotspot.id, &hotspot.shape, background_bounds,
                       hotspot.input_order,
                       exploration && resolved != source.hotspots.end() &&
                           resolved->condition_eligible && resolved->target_available);
        }
    stage.nodes.push_back(std::move(background));

    for (const auto& environment : source.environments) {
        auto node =
            make_node(qualified("environment",
                                authored_key(environment.instance,
                                             room.origins ? &room.origins->environments : nullptr)),
                      environment.plane, environment.order, environment.visible);
        const Rect bounds = canvas_rect(environment.bounds, size);
        node.canvas_bounds = bounds;
        visual(node, environment.visual ? environment.visual : image(environment.asset),
               material(project, environment.material, environment.material_parameters,
                        environment.material_texture_overrides),
               bounds, Color{1, 1, 1, static_cast<float>(environment.opacity)});
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& prop : source.props) {
        auto node = make_node(
            prop_id(authored_key(prop.key, room.origins ? &room.origins->props : nullptr)),
            prop.plane, prop.order, prop.visible);
        node.canvas_bounds = canvas_rect(prop.bounds, size);
        visual(node, image(prop.asset),
               material(project, prop.material, prop.material_parameters,
                        prop.material_texture_overrides),
               *node.canvas_bounds);
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& entry : source.interactables) {
        auto node = make_node(interactable_id(entry), entry.plane, entry.order, entry.visible);
        const Rect bounds = canvas_rect(entry.bounds, size);
        node.canvas_bounds = bounds;
        const auto* definition = world.resolved_configuration(entry.interactable);
        const auto parameters = definition
                                    ? definition->presentation.material_parameters
                                    : std::vector<compiled::MaterialApplicationParameterOverride>{};
        visual(node, entry.visual,
               material(project, entry.material, parameters, entry.material_texture_overrides),
               bounds);
        if (definition) {
            const auto append = [&](const compiled::InteractableHotspotBehavior& hotspot,
                                    const compiled::RectHotspotShape* shape) {
                const auto resolved =
                    std::ranges::find_if(source.hotspots, [&](const auto& candidate) {
                        const auto* ref =
                            std::get_if<compiled::InteractableHotspotRef>(&candidate.ref);
                        return ref && ref->interactable == entry.interactable &&
                               ref->hotspot_id == hotspot.id &&
                               candidate.interactable_occurrence == entry.occurrence;
                    });
                const bool admits = exploration && entry.visible && entry.enabled &&
                                    resolved != source.hotspots.end() &&
                                    resolved->condition_eligible && resolved->target_available;
                add_region(node, hotspot.id, shape, bounds, hotspot.input_order, admits,
                           !shape && resolved != source.hotspots.end() ? resolved->source_image
                                                                       : std::nullopt);
            };
            if (const auto* alpha =
                    std::get_if<compiled::VisualAlphaHotspots>(&definition->presentation.hotspots))
                append(alpha->hotspot, nullptr);
            else if (const auto* custom = std::get_if<compiled::CustomInteractableHotspots>(
                         &definition->presentation.hotspots))
                for (const auto& hotspot : custom->hotspots)
                    append(hotspot, &hotspot.shape);
        }
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& actor : source.actors) {
        auto node = make_node(
            actor_id(authored_key(actor.key, room.origins ? &room.origins->actors : nullptr)),
            actor.plane, actor.order, actor.visible);
        float x = size.width * 0.5f, y = size.height;
        if (actor.room_bounds) {
            const auto bounds = canvas_rect(*actor.room_bounds, size);
            x = bounds.x + bounds.width * 0.5f;
            y = bounds.y + bounds.height;
        } else if (actor.placement.position == compiled::ActorPosition::Left) {
            x *= 0.5f;
        } else if (actor.placement.position == compiled::ActorPosition::Right) {
            x *= 1.5f;
        }
        node.transform.position = {x + static_cast<float>(actor.placement.offset.x * size.width),
                                   y + static_cast<float>(actor.placement.offset.y * size.height),
                                   0};
        node.transform.scale = {static_cast<float>(actor.placement.scale),
                                static_cast<float>(actor.placement.scale), 1};
        for (const auto& layer : actor.layers) {
            auto child =
                make_node(qualified("layer", layer.id), actor.plane, actor.order, layer.visible);
            const auto scale = static_cast<float>(layer.scale);
            child.transform.position = {static_cast<float>(layer.offset.x) * scale,
                                        static_cast<float>(layer.offset.y) * scale, 0};
            child.transform.scale = {scale, scale, 1};
            const auto dimensions =
                visual_size(project, layer.visual, {size.width * 0.32f, size.height * 0.78f});
            visual(child, layer.visual,
                   material(project, layer.material, layer.material_parameters,
                            layer.material_texture_overrides),
                   {-static_cast<float>(layer.anchor.x) * dimensions.width,
                    -static_cast<float>(layer.anchor.y) * dimensions.height, dimensions.width,
                    dimensions.height});
            node.children.push_back(std::move(child));
        }
        stage.nodes.push_back(std::move(node));
    }
    if (room.definition)
        for (const auto& anchor : room.definition->anchors) {
            auto node = make_node(qualified("anchor", anchor.id));
            node.canvas_bounds = canvas_rect(anchor.bounds, size);
            stage.nodes.push_back(std::move(node));
        }
    if (room.definition)
        for (const auto& placement : room.definition->placements) {
            auto node = make_node(qualified("placement", placement.id));
            node.canvas_bounds = canvas_rect(placement.bounds, size);
            stage.nodes.push_back(std::move(node));
        }
    if (room.definition)
        for (const auto& overlay : room.overlays) {
            const auto definition =
                std::ranges::find_if(room.definition->overlays, [&](const auto& value) {
                    return value.id == overlay.overlay;
                });
            // Room overlays are screen Layouts; their Layout mount is still a non-spatial scope.
            stage.nodes.push_back(
                make_node(qualified("overlay", overlay.overlay), PresentationPlane::WorldOverlay,
                          definition == room.definition->overlays.end() ? 0 : definition->order,
                          overlay.visible));
        }
    return stage;
}

} // namespace

Result<RuntimePresentationSnapshot, Diagnostics>
RoomStageProjection::legacy_snapshot(const MountedStage& stage,
                                     RuntimePresentationSnapshot metadata,
                                     const RoomStageOrigins* origins)
{
    std::map<StageNodeId, const MountedStageNode*> roots;
    for (const auto& node : stage.nodes)
        if (!node.parent && node.key.address.terminal.size() == 1)
            roots.emplace(node.key.address.terminal.front(), &node);

    const auto find_node = [&](const std::string& name) -> const MountedStageNode* {
        const auto found = roots.find(identifier<StageNodeId>(name));
        return found == roots.end() ? nullptr : found->second;
    };
    const auto reconcile = [&]<class Entry, class Identify>(std::vector<Entry>& entries,
                                                            Identify identify) {
        for (auto& entry : entries) {
            const auto* node = find_node(identify(entry));
            if (!node)
                return false;
            entry.visible = node->visible;
            entry.plane = node->canvas.plane;
            entry.order = node->canvas.painter_order;
        }
        return true;
    };
    if (!find_node("background") || !find_node("camera") ||
        !reconcile(metadata.actors,
                   [&](const auto& entry) {
                       return actor_id(
                           authored_key(entry.key, origins ? &origins->actors : nullptr));
                   }) ||
        !reconcile(metadata.interactables, interactable_id) ||
        !reconcile(metadata.props,
                   [&](const auto& entry) {
                       return prop_id(authored_key(entry.key, origins ? &origins->props : nullptr));
                   }) ||
        !reconcile(metadata.environments, [&](const auto& entry) {
            return qualified(
                "environment",
                authored_key(entry.instance, origins ? &origins->environments : nullptr));
        }))
        return Result<RuntimePresentationSnapshot, Diagnostics>::failure({Diagnostic{
            .code = "spatial.legacy_bridge_missing_node",
            .message =
                "A legacy world presentation record has no corresponding mounted Stage Node"}});

    for (auto& actor : metadata.actors) {
        const auto* parent =
            find_node(actor_id(authored_key(actor.key, origins ? &origins->actors : nullptr)));
        for (auto& layer : actor.layers) {
            const auto id = identifier<StageNodeId>(qualified("layer", layer.id));
            const auto child = std::ranges::find_if(stage.nodes, [&](const auto& node) {
                return node.parent == parent->occurrence && node.key.address.terminal.back() == id;
            });
            if (child == stage.nodes.end())
                return Result<RuntimePresentationSnapshot, Diagnostics>::failure({Diagnostic{
                    .code = "spatial.legacy_bridge_missing_layer",
                    .message =
                        "A legacy Character layer has no corresponding mounted Stage Node"}});
            layer.visible = child->visible;
        }
    }
    return Result<RuntimePresentationSnapshot, Diagnostics>::success(std::move(metadata));
}

Result<StageOccurrences, Diagnostics>
RoomStageProjection::prepare(const StageOccurrences& previous, const CompiledProject& project,
                             const runtime::RuntimeWorld& world,
                             const std::vector<RoomStageSource>& rooms,
                             const SpatialDefinitions& authored)
{
    std::vector<StageMount> mounts;
    std::map<StageMountKey, Stage> resolved;
    for (const auto& room : rooms) {
        const auto* current = std::get_if<CurrentRoomPresentationOwner>(&room.owner);
        const bool exploration = current != nullptr && room.output_visible;
        if ((current && current->room != room.room) || (room.room && !room.definition) ||
            (!current && !std::holds_alternative<ScenePresentationOwner>(room.owner) &&
             !std::holds_alternative<SessionPresentationOwner>(room.owner)))
            return Result<StageOccurrences, Diagnostics>::failure(
                {Diagnostic{.code = "spatial.invalid_room_owner",
                            .message = "Room Stage requires its Current Room or Scene invocation "
                                       "owner and Room definition"}});
        if (room.mounts.empty()) {
            auto stage = lower_room(project, world, room, exploration);
            StageMountKey key{room.owner, identifier<StageMountSlotId>("default")};
            mounts.push_back({key, stage.id});
            resolved.emplace(std::move(key), std::move(stage));
        } else {
            for (const auto& mount : room.mounts) {
                StageMountKey key{room.owner, mount.slot};
                mounts.push_back({key, mount.stage});
                if (!exploration || !room.output_visible) {
                    const auto found = authored.stages.find(mount.stage);
                    if (found == authored.stages.end())
                        continue;
                    auto stage = found->second;
                    for (auto& output : stage.outputs)
                        if (auto* viewport = std::get_if<ViewportOutput>(&output.target)) {
                            viewport->admits_input = false;
                            viewport->visible = room.output_visible;
                        }
                    resolved.emplace(std::move(key), std::move(stage));
                }
            }
        }
    }
    return previous.prepare(authored, mounts, resolved);
}

Result<void, Diagnostics> RoomStageProjection::recompose(const CompiledProject& project,
                                                         const runtime::RuntimeWorld& world,
                                                         const std::vector<RoomStageSource>& rooms,
                                                         const SpatialDefinitions& authored)
{
    auto candidate = prepare(m_occurrences, project, world, rooms, authored);
    if (!candidate)
        return Result<void, Diagnostics>::failure(std::move(candidate.error()));
    m_occurrences = std::move(candidate).value();
    return Result<void, Diagnostics>::success();
}

} // namespace noveltea::core
