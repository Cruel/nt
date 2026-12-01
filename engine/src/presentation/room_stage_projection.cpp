#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"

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

Size visual_size(const RoomStageCatalog& catalog, const std::optional<compiled::Visual>& visual,
                 Size fallback)
{
    return visual && catalog.visual_size ? catalog.visual_size(*visual).value_or(fallback)
                                         : fallback;
}

std::optional<compiled::MaterialApplication>
material(const RoomStageCatalog& catalog, const std::optional<MaterialId>& id,
         const std::vector<compiled::MaterialApplicationParameterOverride>& parameters,
         const std::vector<PresentationMaterialTextureOverride>& textures)
{
    if (!id)
        return std::nullopt;
    compiled::MaterialApplication result{*id, parameters, {}};
    if (catalog.texture_asset)
        for (const auto& texture : textures)
            if (auto asset = catalog.texture_asset(texture.source))
                result.textures.push_back({texture.name, *asset});
    return result;
}

void visual(StageNode& node, std::optional<compiled::Visual> source,
            std::optional<compiled::MaterialApplication> application, Rect bounds,
            std::optional<Color> color = std::nullopt, Rect source_uv = {0, 0, 1, 1})
{
    if (source || application || color)
        node.attachments.emplace_back(
            Visual{std::move(source), std::move(application), true, color, bounds, source_uv});
}

// Resolve legacy application inputs at the lowering boundary. A realized Sprite
// must never need to consult gameplay Property state or a presentation family.
void bind_material_parameters(StageNode& node, const RuntimePresentationSnapshot& snapshot,
                              const std::optional<PresentationOwner>& owner,
                              const MaterialOccurrence& occurrence)
{
    if (!owner)
        return;
    for (auto& attachment : node.attachments) {
        auto* sprite = std::get_if<Visual>(&attachment);
        if (!sprite || !sprite->material)
            continue;
        auto& parameters = sprite->material->parameters;
        for (const auto& projected : snapshot.material_parameters) {
            if (projected.owner != *owner || projected.occurrence != occurrence ||
                projected.material != sprite->material->material)
                continue;
            std::optional<compiled::MaterialApplicationParameterOverride> value;
            if (projected.value) {
                // MaterialParameterType and MaterialParameterValue deliberately use
                // the same scalar/vector/color/int/bool ordering.
                value = compiled::MaterialApplicationParameterOverride{
                    projected.parameter,
                    static_cast<compiled::MaterialParameterType>(projected.value->index()),
                    compiled::MaterialApplicationLiteralSource{*projected.value}};
            } else if (projected.standard_facet) {
                value = compiled::MaterialApplicationParameterOverride{
                    projected.parameter, compiled::MaterialParameterType::Float,
                    compiled::MaterialApplicationStandardFacetSource{
                        static_cast<compiled::MaterialApplicationStandardFacet>(
                            *projected.standard_facet)}};
            }
            if (!value)
                continue;
            const auto found = std::ranges::find_if(parameters, [&](const auto& parameter) {
                return parameter.name == projected.parameter;
            });
            if (found != parameters.end())
                *found = std::move(*value);
            else
                parameters.push_back(std::move(*value));
            sprite->material_clocks.insert_or_assign(projected.parameter, projected.clock);
        }
    }
}

std::string actor_id(const ActorPresentationKey& key)
{
    return stage_actor_address(key).terminal.front().text();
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
                const std::optional<AssetId>& mask = std::nullopt, Rect owner_uv = {0, 0, 1, 1})
{
    Rect bounds = owner_bounds;
    Rect region_uv = owner_uv;
    bool include_max_x = true, include_max_y = true;
    if (rect) {
        const auto shape = canvas_rect(rect->bounds, {1, 1});
        const auto right = shape.x + shape.width, bottom = shape.y + shape.height;
        const auto left = std::max(shape.x, owner_uv.x), top = std::max(shape.y, owner_uv.y);
        const auto clipped_right = std::min(right, owner_uv.x + owner_uv.width);
        const auto clipped_bottom = std::min(bottom, owner_uv.y + owner_uv.height);
        if (clipped_right <= left || clipped_bottom <= top) {
            // Keep the authored occurrence address even when the crop removes its geometry.
            admits_input = false;
            region_uv = shape;
        } else {
            region_uv = {left, top, clipped_right - left, clipped_bottom - top};
            include_max_x = clipped_right < right || right >= 1;
            include_max_y = clipped_bottom < bottom || bottom >= 1;
        }
        bounds = {owner_bounds.x + (region_uv.x - owner_uv.x) / owner_uv.width * owner_bounds.width,
                  owner_bounds.y +
                      (region_uv.y - owner_uv.y) / owner_uv.height * owner_bounds.height,
                  region_uv.width / owner_uv.width * owner_bounds.width,
                  region_uv.height / owner_uv.height * owner_bounds.height};
    }
    node.attachments.emplace_back(InputRegion{identifier<InputRegionId>(id.text()), bounds, mask,
                                              1.0f / 255.0f, !rect, admits_input, order, region_uv,
                                              include_max_x, include_max_y});
}

Stage lower_room(const RoomStageCatalog& catalog, const RoomStageSource& room, bool exploration)
{
    const auto& source = room.presentation;
    const auto& reference = catalog.reference_size;
    const RoomStageGeometry geometry =
        room.bounded_geometry ? *room.bounded_geometry
        : room.definition     ? RoomStageGeometry{&room.definition->presentation_space,
                                              room.definition->anchors, room.definition->placements,
                                              room.definition->hotspots, room.definition->overlays}
                              : RoomStageGeometry{};
    const compiled::WorldPresentationSpace fallback{
        .size = {static_cast<double>(reference.width), static_cast<double>(reference.height)},
        .bounds = std::nullopt,
        .edge_policy = compiled::WorldPresentationEdgePolicy::Contain,
        .default_view = {{reference.width * 0.5, reference.height * 0.5}, 1, 0},
        .views = {}};
    const auto& space = source.camera    ? source.camera->space
                        : geometry.space ? *geometry.space
                                         : fallback;
    const auto view =
        resolve_canvas_camera_view(space, source.camera ? source.camera->view : space.default_view);
    const Size size{static_cast<float>(space.size.x), static_cast<float>(space.size.y)};
    const Size logical{static_cast<float>(reference.width), static_cast<float>(reference.height)};
    const Size world_per_pixel{size.width / logical.width, size.height / logical.height};
    const Rect full{0, 0, size.width, size.height};
    const auto* scene = std::get_if<ScenePresentationOwner>(&room.owner);
    const auto stage_id = room.room ? qualified("room", *room.room)
                          : scene   ? qualified("scene", scene->scene)
                                    : "session-canvas";
    Stage stage{identifier<StageId>(stage_id), StageSpace::Canvas2D, {}, {}};
    auto camera = make_node("camera");
    camera.transform.position = {static_cast<float>(view.center.x) - size.width / 2,
                                 static_cast<float>(view.center.y) - size.height / 2, 0};
    camera.transform.rotation =
        euler_yxz_degrees({0, 0, static_cast<float>(view.rotation_degrees)});
    camera.attachments.emplace_back(Camera{Canvas2D{size, static_cast<float>(view.zoom)}});
    stage.outputs.push_back(
        {{{}, {camera.id}},
         ViewportOutput{.admits_input = exploration, .visible = room.output_visible}});
    stage.nodes.push_back(std::move(camera));

    auto background = make_node("background", PresentationPlane::WorldBackground);
    Rect background_bounds = full;
    Rect background_uv{0, 0, 1, 1};
    if (source.background) {
        const auto& value = *source.background;
        if (value.color)
            visual(background, {}, {}, full, parse_color(*value.color));
        const auto raster = image(value.asset);
        const auto fitted =
            fit_canvas_raster(logical, visual_size(catalog, raster, logical), value.fit);
        background_bounds = {fitted.bounds.x * world_per_pixel.width,
                             fitted.bounds.y * world_per_pixel.height,
                             fitted.bounds.width * world_per_pixel.width,
                             fitted.bounds.height * world_per_pixel.height};
        background_uv = fitted.source_uv;
        visual(background, raster,
               material(catalog, value.material, value.material_parameters,
                        value.material_texture_overrides),
               background_bounds, std::nullopt, background_uv);
        bind_material_parameters(background, source, value.material_owner,
                                 BackgroundMaterialOccurrence{});
    }
    for (const auto& hotspot : geometry.hotspots) {
        const auto resolved = std::ranges::find_if(source.hotspots, [&](const auto& entry) {
            const auto* ref = std::get_if<compiled::RoomHotspotRef>(&entry.ref);
            return ref && ref->hotspot_id == hotspot.id;
        });
        add_region(background, hotspot.id, &hotspot.shape, background_bounds, hotspot.input_order,
                   exploration && source.background &&
                       (source.background->asset || source.background->material) &&
                       resolved != source.hotspots.end() && resolved->condition_eligible &&
                       resolved->target_available,
                   std::nullopt, background_uv);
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
               material(catalog, environment.material, environment.material_parameters,
                        environment.material_texture_overrides),
               bounds, Color{1, 1, 1, static_cast<float>(environment.opacity)});
        bind_material_parameters(node, source, environment.owner,
                                 EnvironmentMaterialOccurrence{environment.instance});
        for (auto& attachment : node.attachments)
            if (auto* sprite = std::get_if<Visual>(&attachment)) {
                sprite->clock = environment.clock;
                sprite->scroll_per_second = {static_cast<float>(environment.scroll_per_second.x),
                                             static_cast<float>(environment.scroll_per_second.y)};
            }
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& prop : source.props) {
        auto node = make_node(
            prop_id(authored_key(prop.key, room.origins ? &room.origins->props : nullptr)),
            prop.plane, prop.order, prop.visible);
        node.canvas_bounds = canvas_rect(prop.bounds, size);
        visual(node, image(prop.asset),
               material(catalog, prop.material, prop.material_parameters,
                        prop.material_texture_overrides),
               *node.canvas_bounds);
        if (const auto* scoped = std::get_if<ScopedPropPresentationKey>(&prop.key)) {
            bind_material_parameters(node, source, prop.owner,
                                     PropMaterialOccurrence{scoped->instance});
        } else if (const auto* room_prop = std::get_if<RoomPropPresentationKey>(&prop.key)) {
            auto instance = PresentationPropInstanceId::create(
                "room-" + std::to_string(room_prop->room.text().size()) + "-" +
                room_prop->room.text() + "-prop-" + room_prop->prop.text());
            if (instance)
                bind_material_parameters(node, source, prop.owner,
                                         PropMaterialOccurrence{instance.value()});
        }
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& entry : source.interactables) {
        auto node = make_node(interactable_id(entry), entry.plane, entry.order, entry.visible);
        const Rect bounds = canvas_rect(entry.bounds, size);
        node.canvas_bounds = bounds;
        const auto* definition = catalog.interactable_presentation
                                     ? catalog.interactable_presentation(entry.interactable)
                                     : nullptr;
        const auto parameters = definition
                                    ? definition->material_parameters
                                    : std::vector<compiled::MaterialApplicationParameterOverride>{};
        visual(node, entry.visual,
               material(catalog, entry.material, parameters, entry.material_texture_overrides),
               bounds);
        bind_material_parameters(node, source, entry.material_owner,
                                 InteractableMaterialOccurrence{entry.interactable});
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
                    std::get_if<compiled::VisualAlphaHotspots>(&definition->hotspots))
                append(alpha->hotspot, nullptr);
            else if (const auto* custom =
                         std::get_if<compiled::CustomInteractableHotspots>(&definition->hotspots))
                for (const auto& hotspot : custom->hotspots)
                    append(hotspot, &hotspot.shape);
        }
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& actor : source.actors) {
        auto node = make_node(
            actor_id(authored_key(actor.key, room.origins ? &room.origins->actors : nullptr)),
            actor.plane, actor.order, actor.visible && actor.enabled);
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
            child.transform.position = {
                static_cast<float>(layer.offset.x) * scale * world_per_pixel.width,
                static_cast<float>(layer.offset.y) * scale * world_per_pixel.height, 0};
            child.transform.scale = {scale, scale, 1};
            const auto pixels =
                visual_size(catalog, layer.visual, {logical.width * 0.32f, logical.height * 0.78f});
            const Size dimensions{pixels.width * world_per_pixel.width,
                                  pixels.height * world_per_pixel.height};
            visual(child, layer.visual,
                   material(catalog, layer.material, layer.material_parameters,
                            layer.material_texture_overrides),
                   {-static_cast<float>(layer.anchor.x) * dimensions.width,
                    -static_cast<float>(layer.anchor.y) * dimensions.height, dimensions.width,
                    dimensions.height});
            bind_material_parameters(child, source, actor.material_owner,
                                     ActorMaterialOccurrence{actor.key, layer.id});
            if (child.attachments.empty() && !actor.animation_clips.empty())
                child.attachments.emplace_back(
                    Visual{std::nullopt,
                           std::nullopt,
                           true,
                           std::nullopt,
                           {-static_cast<float>(layer.anchor.x) * dimensions.width,
                            -static_cast<float>(layer.anchor.y) * dimensions.height,
                            dimensions.width, dimensions.height}});
            for (auto& attachment : child.attachments) {
                auto* sprite = std::get_if<Visual>(&attachment);
                if (!sprite)
                    continue;
                sprite->base_visible = layer.visible && (layer.visual || layer.material);
                if (actor.idle) {
                    const auto kind = actor.idle->kind == compiled::CharacterIdleKind::Bob
                                          ? SpriteOscillationKind::Vertical
                                          : (actor.idle->kind == compiled::CharacterIdleKind::Sway
                                                 ? SpriteOscillationKind::Horizontal
                                                 : SpriteOscillationKind::Scale);
                    sprite->oscillation =
                        SpriteOscillation{kind, static_cast<float>(actor.idle->amplitude),
                                          actor.idle->period_ms, actor.idle->clock};
                }
                for (const auto& clip : actor.animation_clips) {
                    SpriteTrack track{clip.id.text(), clip.clock, {}};
                    for (const auto& frame : clip.frames) {
                        auto animated = layer;
                        const auto patch =
                            std::ranges::find_if(frame.layers, [&](const auto& value) {
                                return value.layer_id == layer.id;
                            });
                        bool replace_source = false, replace_material = false;
                        if (patch != frame.layers.end()) {
                            replace_source = patch->visual.specified;
                            replace_material = patch->material.specified;
                            if (replace_source)
                                animated.visual = patch->visual.value;
                            if (replace_material) {
                                animated.material = patch->material.value;
                                animated.material_parameters = patch->material_parameters;
                                animated.material_texture_overrides.clear();
                            }
                            if (patch->anchor)
                                animated.anchor = *patch->anchor;
                            if (patch->offset)
                                animated.offset = *patch->offset;
                            if (patch->scale)
                                animated.scale = *patch->scale;
                            if (patch->visible)
                                animated.visible = *patch->visible;
                        }
                        const auto sample_pixels =
                            visual_size(catalog, animated.visual,
                                        {logical.width * 0.32f, logical.height * 0.78f});
                        const auto ratio =
                            scale > 0 ? static_cast<float>(animated.scale) / scale : 1.0f;
                        const Size sample_size{sample_pixels.width * world_per_pixel.width * ratio,
                                               sample_pixels.height * world_per_pixel.height *
                                                   ratio};
                        const float offset_x =
                            scale > 0 ? (static_cast<float>(animated.offset.x * animated.scale) *
                                             world_per_pixel.width -
                                         child.transform.position.x) /
                                            scale
                                      : 0;
                        const float offset_y =
                            scale > 0 ? (static_cast<float>(animated.offset.y * animated.scale) *
                                             world_per_pixel.height -
                                         child.transform.position.y) /
                                            scale
                                      : 0;
                        auto application =
                            material(catalog, animated.material, animated.material_parameters,
                                     animated.material_texture_overrides);
                        if (replace_material && application && patch != frame.layers.end())
                            application->textures = patch->material_textures;
                        if (!replace_material)
                            application = sprite->material;
                        track.frames.push_back(
                            {frame.duration_ms,
                             {offset_x - static_cast<float>(animated.anchor.x) * sample_size.width,
                              offset_y - static_cast<float>(animated.anchor.y) * sample_size.height,
                              sample_size.width, sample_size.height},
                             animated.visible && (animated.visual || animated.material),
                             replace_source,
                             replace_material,
                             animated.visual,
                             std::move(application)});
                    }
                    sprite->tracks.push_back(std::move(track));
                }
                if (actor.speaking && actor.automatic_animations.speaking)
                    sprite->automatic_track = SpriteAutomaticTrack{
                        actor.automatic_animations.speaking->clip_id.text(), 0};
                else if (actor.automatic_animations.blink)
                    sprite->automatic_track =
                        SpriteAutomaticTrack{actor.automatic_animations.blink->clip_id.text(),
                                             actor.automatic_animations.blink->interval_ms};
                if (!sprite->tracks.empty())
                    child.visible = true;
            }
            node.children.push_back(std::move(child));
        }
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& anchor : geometry.anchors) {
        auto node = make_node(qualified("anchor", anchor.id));
        node.canvas_bounds = canvas_rect(anchor.bounds, size);
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& placement : geometry.placements) {
        auto node = make_node(qualified("placement", placement.id));
        node.canvas_bounds = canvas_rect(placement.bounds, size);
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& overlay : room.overlays) {
        const auto definition = std::ranges::find_if(
            geometry.overlays, [&](const auto& value) { return value.id == overlay.overlay; });
        // Room overlays are screen Layouts; their Layout mount is still a non-spatial scope.
        stage.nodes.push_back(make_node(
            qualified("overlay", overlay.overlay), PresentationPlane::WorldOverlay,
            definition == geometry.overlays.end() ? 0 : definition->order, overlay.visible));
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
    const auto raster = [](const MountedStageNode& node) -> const Visual* {
        for (const auto& attachment : node.attachments)
            if (const auto* visual = std::get_if<Visual>(&attachment);
                visual && (visual->source || visual->material))
                return visual;
        return nullptr;
    };
    const auto material_id = [](const Visual* visual) -> std::optional<MaterialId> {
        return visual && visual->material ? std::optional{visual->material->material}
                                          : std::nullopt;
    };
    const auto raster_asset = [](const Visual* visual) -> std::optional<AssetId> {
        if (visual && visual->source)
            if (const auto* still = std::get_if<compiled::ImageVisual>(&*visual->source))
                return still->image;
        return std::nullopt;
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
            if constexpr (std::is_same_v<Entry, PresentationInteractable>) {
                const auto* visual = raster(*node);
                entry.visual = visual ? visual->source : std::nullopt;
                entry.material = material_id(visual);
            } else if constexpr (std::is_same_v<Entry, PresentationProp>) {
                const auto* visual = raster(*node);
                if (visual && visual->source &&
                    !std::holds_alternative<compiled::ImageVisual>(*visual->source))
                    return false;
                entry.asset = raster_asset(visual);
                entry.material = material_id(visual);
            } else if constexpr (std::is_same_v<Entry, PresentationEnvironment>) {
                const auto* visual = raster(*node);
                const auto material = material_id(visual);
                if (!material)
                    return false;
                entry.material = *material;
                if (entry.visual ||
                    (visual->source &&
                     std::holds_alternative<compiled::AnimationVisual>(*visual->source)))
                    entry.visual = visual->source;
                else
                    entry.asset = raster_asset(visual);
            }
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

    if (metadata.background) {
        const auto* visual = raster(*find_node("background"));
        if (visual && visual->source &&
            !std::holds_alternative<compiled::ImageVisual>(*visual->source))
            return Result<RuntimePresentationSnapshot, Diagnostics>::failure(
                {Diagnostic{.code = "spatial.legacy_bridge_background",
                            .message = "Legacy background requires an image Visual"}});
        metadata.background->asset = raster_asset(visual);
        metadata.background->material = material_id(visual);
    }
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
            const auto* visual = raster(*child);
            for (const auto& attachment : child->attachments)
                if (const auto* sprite = std::get_if<Visual>(&attachment))
                    layer.visible = sprite->base_visible;
            layer.visual = visual ? visual->source : std::nullopt;
            layer.material = material_id(visual);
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
    const auto& reference = project.settings().display.reference_resolution;
    const RoomStageCatalog catalog{
        {static_cast<float>(reference.width), static_cast<float>(reference.height)},
        [&](const compiled::Visual& visual) -> std::optional<Size> {
            if (const auto* still = std::get_if<compiled::ImageVisual>(&visual)) {
                if (const auto* asset = project.find_asset(still->image);
                    asset && asset->width && asset->height)
                    return Size{static_cast<float>(*asset->width),
                                static_cast<float>(*asset->height)};
            } else if (const auto* animation = project.find_animation(
                           std::get<compiled::AnimationVisual>(visual).animation)) {
                return Size{static_cast<float>(animation->canvas.width),
                            static_cast<float>(animation->canvas.height)};
            }
            return std::nullopt;
        },
        [&](std::string_view path) -> std::optional<AssetId> {
            for (const auto& asset : project.assets())
                if (path == "project:/" + asset.path)
                    return asset.id;
            return std::nullopt;
        },
        [&](const InteractableInstanceId& id) -> const compiled::InteractablePresentation* {
            if (const auto* definition = world.resolved_configuration(id))
                return &definition->presentation;
            return nullptr;
        }};
    return prepare(previous, catalog, rooms, authored);
}

Result<StageOccurrences, Diagnostics>
RoomStageProjection::prepare(const StageOccurrences& previous, const RoomStageCatalog& catalog,
                             const std::vector<RoomStageSource>& rooms,
                             const SpatialDefinitions& authored)
{
    std::vector<StageMount> mounts;
    std::map<StageMountKey, Stage> resolved;
    std::map<StageNodeKey, StageNodeKey> aliases;
    for (const auto& room : rooms) {
        const auto* current = std::get_if<CurrentRoomPresentationOwner>(&room.owner);
        const bool exploration = current != nullptr && room.output_visible;
        if ((current && current->room != room.room) ||
            (room.room && !room.definition && !room.bounded_geometry) ||
            (!current && !std::holds_alternative<ScenePresentationOwner>(room.owner) &&
             !std::holds_alternative<SessionPresentationOwner>(room.owner) &&
             !(room.bounded_geometry &&
               std::holds_alternative<ShellPresentationOwner>(room.owner))))
            return Result<StageOccurrences, Diagnostics>::failure(
                {Diagnostic{.code = "spatial.invalid_room_owner",
                            .message = "Room Stage requires its Current Room or Scene invocation "
                                       "owner and Room definition"}});
        if (room.mounts.empty()) {
            auto stage = lower_room(catalog, room, exploration);
            StageMountKey key{room.owner, identifier<StageMountSlotId>("default")};
            if (room.origins) {
                for (const auto& [semantic, authored] : room.origins->actors) {
                    aliases.emplace(StageNodeKey{key, stage_actor_address(semantic)},
                                    StageNodeKey{key, stage_actor_address(authored)});
                    const auto actor =
                        std::ranges::find_if(room.presentation.actors, [&](const auto& value) {
                            return value.key == semantic;
                        });
                    if (actor != room.presentation.actors.end())
                        for (const auto& layer : actor->layers)
                            aliases.emplace(
                                StageNodeKey{key, stage_actor_layer_address(semantic, layer.id)},
                                StageNodeKey{key, stage_actor_layer_address(authored, layer.id)});
                }
                for (const auto& [semantic, authored] : room.origins->environments)
                    aliases.emplace(
                        StageNodeKey{
                            key,
                            {{}, {identifier<StageNodeId>(qualified("environment", semantic))}}},
                        StageNodeKey{
                            key,
                            {{}, {identifier<StageNodeId>(qualified("environment", authored))}}});
                for (const auto& [semantic, authored] : room.origins->props)
                    aliases.emplace(
                        StageNodeKey{key, {{}, {identifier<StageNodeId>(prop_id(semantic))}}},
                        StageNodeKey{key, {{}, {identifier<StageNodeId>(prop_id(authored))}}});
            }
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
    auto candidate = previous.prepare(authored, mounts, resolved);
    if (candidate)
        candidate.value_if()->bind_operation_aliases(std::move(aliases));
    return candidate;
}

const PresentationHotspot*
RoomStageProjection::semantic_hotspot(const StageSnapshot& stages,
                                      const RuntimePresentationSnapshot& metadata,
                                      const SpatialHitResult& hit)
{
    if (!metadata.current_room || metadata.mode != PresentationRuntimeMode::Room)
        return nullptr;
    for (const auto& stage : stages.stages) {
        const auto* owner = std::get_if<CurrentRoomPresentationOwner>(&stage.key.owner);
        if (!owner || owner->room != *metadata.current_room)
            continue;
        const bool admits = std::ranges::any_of(stage.outputs, [](const auto& output) {
            const auto* viewport = std::get_if<ViewportOutput>(&output.target);
            return viewport && viewport->visible && viewport->admits_input;
        });
        if (!admits)
            continue;
        const auto node = std::ranges::find_if(
            stage.nodes, [&](const auto& candidate) { return candidate.occurrence == hit.node; });
        if (node == stage.nodes.end() || !node->visible || node->parent ||
            node->key.address.terminal.size() != 1)
            continue;
        const auto region = std::ranges::find_if(node->attachments, [&](const auto& attachment) {
            const auto* input = std::get_if<InputRegion>(&attachment);
            return input && input->id == hit.region && input->admits_input;
        });
        if (region == node->attachments.end())
            return nullptr;
        for (const auto& hotspot : metadata.hotspots) {
            if (!hotspot.condition_eligible || !hotspot.target_available)
                continue;
            const bool matches = std::visit(
                [&](const auto& ref) {
                    if (ref.hotspot_id.text() != hit.region.text())
                        return false;
                    using Ref = std::decay_t<decltype(ref)>;
                    if constexpr (std::is_same_v<Ref, compiled::RoomHotspotRef>) {
                        return ref.room == owner->room &&
                               node->key.address.terminal.front().text() == "background";
                    } else {
                        return std::ranges::any_of(metadata.interactables, [&](const auto& entry) {
                            return entry.interactable == ref.interactable &&
                                   entry.occurrence == hotspot.interactable_occurrence &&
                                   (!hotspot.interactable_placement ||
                                    entry.placement == *hotspot.interactable_placement) &&
                                   entry.enabled && entry.visible &&
                                   interactable_id(entry) ==
                                       node->key.address.terminal.front().text();
                        });
                    }
                },
                hotspot.ref);
            if (matches)
                return &hotspot;
        }
        return nullptr;
    }
    return nullptr;
}

std::optional<compiled::ResolvedHotspotTarget>
RoomStageProjection::semantic_hotspot_target(const StageSnapshot& stages,
                                             const RuntimePresentationSnapshot& metadata,
                                             const SpatialHitResult& hit)
{
    const auto* hotspot = semantic_hotspot(stages, metadata, hit);
    return hotspot ? std::optional{hotspot->target} : std::nullopt;
}

std::vector<StageNodeKey>
RoomStageProjection::material_operation_nodes(const StageSnapshot& stages,
                                              const RuntimePresentationSnapshot& metadata,
                                              const MaterialParameterOperationTarget& target)
{
    std::vector<StageNodeAddress> addresses;
    const bool wide = std::holds_alternative<MaterialWideMaterialOccurrence>(target.occurrence);
    const auto* definition =
        std::get_if<InteractableDefinitionMaterialOccurrence>(&target.occurrence);
    const auto matches = [&](const std::optional<PresentationOwner>& owner,
                             const MaterialOccurrence& occurrence,
                             const std::optional<MaterialId>& material) {
        return owner && material == std::optional{target.material} &&
               (wide || (*owner == target.owner && occurrence == target.occurrence));
    };
    const auto root = [&](std::string name) {
        addresses.push_back({{}, {identifier<StageNodeId>(std::move(name))}});
    };
    if (metadata.background &&
        matches(metadata.background->material_owner, BackgroundMaterialOccurrence{},
                metadata.background->material))
        root("background");
    for (const auto& actor : metadata.actors)
        for (const auto& layer : actor.layers)
            if (matches(actor.material_owner, ActorMaterialOccurrence{actor.key, layer.id},
                        layer.material))
                addresses.push_back(stage_actor_layer_address(actor.key, layer.id));
    for (const auto& prop : metadata.props) {
        std::optional<PresentationPropInstanceId> instance;
        if (const auto* scoped = std::get_if<ScopedPropPresentationKey>(&prop.key))
            instance = scoped->instance;
        else if (const auto* room = std::get_if<RoomPropPresentationKey>(&prop.key)) {
            auto created = PresentationPropInstanceId::create(
                "room-" + std::to_string(room->room.text().size()) + "-" + room->room.text() +
                "-prop-" + room->prop.text());
            if (created)
                instance = created.value();
        }
        if (instance && matches(prop.owner, PropMaterialOccurrence{*instance}, prop.material))
            root(prop_id(prop.key));
    }
    for (const auto& environment : metadata.environments)
        if (matches(environment.owner, EnvironmentMaterialOccurrence{environment.instance},
                    environment.material))
            root(qualified("environment", environment.instance));
    for (const auto& interactable : metadata.interactables) {
        if (matches(interactable.material_owner,
                    InteractableMaterialOccurrence{interactable.interactable},
                    interactable.material) ||
            (definition &&
             interactable.material_definition == std::optional{definition->definition} &&
             interactable.material == std::optional{target.material}))
            root(interactable_id(interactable));
    }
    std::vector<StageNodeKey> result;
    for (const auto& stage : stages.stages) {
        if (std::ranges::none_of(stages.outputs, [&](const auto& output) {
                const auto* viewport = std::get_if<ViewportOutput>(&output.target);
                return output.stage == stage.key && (!viewport || viewport->visible);
            }))
            continue;
        for (const auto& address : addresses) {
            StageNodeKey key{stage.key, address};
            if (const auto alias = stages.operation_aliases.find(key);
                alias != stages.operation_aliases.end())
                key = alias->second;
            if (std::ranges::any_of(stage.nodes,
                                    [&](const auto& node) { return node.key == key; }) &&
                std::ranges::find(result, key) == result.end())
                result.push_back(std::move(key));
        }
    }
    return result;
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
