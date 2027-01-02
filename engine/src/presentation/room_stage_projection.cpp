#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/core/room_presentation_contracts.hpp"
#include "noveltea/core/session_state.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <type_traits>

namespace noveltea::core {
namespace {

template<class Id> Id identifier(std::string value) { return Id::create(std::move(value)).value(); }

// Length-prefix every semantic component so different compound keys cannot alias.
template<class... Ids> std::string qualified(std::string kind, const Ids&... ids)
{
    const auto append = [&](const auto& id) {
        kind.push_back('-');
        kind += std::to_string(id.text().size());
        kind.push_back('-');
        kind += id.text();
    };
    (append(ids), ...);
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
    return stage_interactable_material(entry).address.terminal.front().text();
}

std::optional<StageNodeId> hotspot_node_id(const compiled::InteractableHotspotRef& ref,
                                           const PresentationHotspot& hotspot)
{
    // The resolved Hotspot already carries the same occurrence identity used
    // to lower its owning Input Region. The admitted Region proves visibility
    // and eligibility; do not search a parallel Interactable family snapshot.
    if (hotspot.interactable_occurrence)
        return std::visit(
            [](const auto& occurrence) {
                using T = std::decay_t<decltype(occurrence)>;
                if constexpr (std::is_same_v<T, RoomInteractableEntryId>)
                    return stage_semantic_node("interactable-entry", occurrence);
                else
                    return stage_semantic_node("interactable-dynamic", occurrence.interactable);
            },
            *hotspot.interactable_occurrence);
    if (hotspot.interactable_placement)
        return stage_semantic_node("interactable-placement", ref.interactable,
                                   hotspot.interactable_placement->placement_id);
    return std::nullopt;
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
    node.attachments.emplace_back(InputRegion{.id = identifier<InputRegionId>(id.text()),
                                              .shape = bounds,
                                              .alpha_mask = mask,
                                              .alpha_threshold = 1.0f / 255.0f,
                                              .sample_visual_alpha = !rect,
                                              .admits_input = admits_input,
                                              .input_order = order,
                                              .source_uv = region_uv,
                                              .include_max_x = include_max_x,
                                              .include_max_y = include_max_y,
                                              .legacy_owner_order = true});
}

StageNode lower_actor(const RoomStageCatalog& catalog, const PresentationLoweringDraft& source,
                      const PresentationActor& actor, Size size, Size logical, Size world_per_pixel,
                      const RoomStageOrigins* origins, bool bounded_geometry)
{
    auto node = make_node(actor_id(authored_key(actor.key, origins ? &origins->actors : nullptr)),
                          actor.plane, actor.order, actor.visible && actor.enabled);
    if (bounded_geometry)
        if (const auto* key = std::get_if<RoomCastActorKey>(&actor.key)) {
            node.room_authoring_target = key->entry;
            if (actor.room_placement)
                node.room_authoring_placement = actor.room_placement->placement_id;
        }
    if (actor.model) {
        node.transform = actor.model->alignment;
        const auto scale = static_cast<float>(actor.placement.scale);
        node.transform.scale.x *= scale;
        node.transform.scale.y *= scale;
        node.transform.scale.z *= scale;
        auto model = actor.model->attachment;
        if (model.character) {
            model.character->actor_speaking = actor.speaking;
            model.character->speaker_sync = actor.speaker_sync;
        }
        node.attachments.emplace_back(std::move(model));
        if (actor.idle && actor.idle->period_ms > 0) {
            const auto period = static_cast<std::int64_t>(std::clamp<std::uint64_t>(
                actor.idle->period_ms, 1, static_cast<std::uint64_t>(max_motion_time_ms)));
            const auto kind = actor.idle->kind == compiled::CharacterIdleKind::Bob
                                  ? MotionOscillationKind::Vertical
                              : actor.idle->kind == compiled::CharacterIdleKind::Sway
                                  ? MotionOscillationKind::Horizontal
                                  : MotionOscillationKind::Scale;
            auto amplitude = actor.idle->amplitude;
            if (kind == MotionOscillationKind::Scale && std::abs(amplitude) >= 1.0)
                amplitude = std::copysign(0.999999, amplitude);
            node.ambient_motion = MotionTrack{
                .id = identifier<MotionTrackId>("idle-" + actor.idle->id.text()),
                .duration_ms = period,
                .root =
                    MotionSegment{
                        period,
                        MotionOscillate{
                            {}, kind, amplitude, period, 0, MotionSpace::Local, actor.idle->clock}},
                .loop = MotionTrackLoop::Loop,
                .blend = MotionBlend::Additive,
                .playback_rate = 1,
                .clock = actor.idle->clock,
                .markers = {}};
        }
        return node;
    }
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
                               y + static_cast<float>(actor.placement.offset.y * size.height), 0};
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
        bind_material_parameters(child, source.publication, actor.material_owner,
                                 stage_actor_material(actor.key, layer.id));
        if (child.attachments.empty() &&
            (!actor.animation_clips.empty() || actor.expression_channel))
            child.attachments.emplace_back(
                Visual{std::nullopt,
                       std::nullopt,
                       true,
                       std::nullopt,
                       {-static_cast<float>(layer.anchor.x) * dimensions.width,
                        -static_cast<float>(layer.anchor.y) * dimensions.height, dimensions.width,
                        dimensions.height}});
        if (actor.idle && actor.idle->period_ms > 0) {
            const auto period = static_cast<std::int64_t>(std::clamp<std::uint64_t>(
                actor.idle->period_ms, 1, static_cast<std::uint64_t>(max_motion_time_ms)));
            const auto kind = actor.idle->kind == compiled::CharacterIdleKind::Bob
                                  ? MotionOscillationKind::Vertical
                                  : (actor.idle->kind == compiled::CharacterIdleKind::Sway
                                         ? MotionOscillationKind::Horizontal
                                         : MotionOscillationKind::Scale);
            double amplitude = actor.idle->kind == compiled::CharacterIdleKind::Bob
                                   ? -actor.idle->amplitude
                                   : actor.idle->amplitude;
            if (kind == MotionOscillationKind::Scale && std::abs(amplitude) >= 1.0)
                amplitude = std::copysign(0.999999, amplitude);
            child.ambient_motion =
                MotionTrack{.id = identifier<MotionTrackId>("idle-" + actor.idle->id.text()),
                            .duration_ms = period,
                            .root = MotionSegment{period, MotionOscillate{{},
                                                                          kind,
                                                                          amplitude,
                                                                          period,
                                                                          0,
                                                                          MotionSpace::Viewport,
                                                                          actor.idle->clock}},
                            .loop = MotionTrackLoop::Loop,
                            .blend = MotionBlend::Additive,
                            .playback_rate = 1.0,
                            .clock = actor.idle->clock,
                            .markers = {}};
        }
        for (auto& attachment : child.attachments) {
            auto* sprite = std::get_if<Visual>(&attachment);
            if (!sprite)
                continue;
            sprite->base_visible = layer.visible && (layer.visual || layer.material);
            for (const auto& clip : actor.animation_clips) {
                SpriteTrack track{clip.id.text(), clip.clock, {}};
                for (const auto& frame : clip.frames) {
                    auto animated = layer;
                    const auto patch = std::ranges::find_if(frame.layers, [&](const auto& value) {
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
                    const auto sample_pixels = visual_size(
                        catalog, animated.visual, {logical.width * 0.32f, logical.height * 0.78f});
                    const auto ratio =
                        scale > 0 ? static_cast<float>(animated.scale) / scale : 1.0f;
                    const Size sample_size{sample_pixels.width * world_per_pixel.width * ratio,
                                           sample_pixels.height * world_per_pixel.height * ratio};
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
            if (const auto& speaking = actor.automatic_animations.speaking)
                sprite->speaking_track = SpriteSpeakingTrack{{speaking->clip_id.text(), 0},
                                                             actor.character,
                                                             speaking->sync_mode,
                                                             speaking->voice_threshold,
                                                             actor.speaking};
            if (actor.automatic_animations.blink)
                sprite->automatic_track =
                    SpriteAutomaticTrack{actor.automatic_animations.blink->clip_id.text(), 0,
                                         actor.automatic_animations.blink->timing()};
            sprite->expression_channel = actor.expression_channel;
            // An unseen layer stays mounted, so it can hold outgoing art during a fade.
            if (!sprite->tracks.empty() || actor.expression_channel)
                child.visible = true;
        }
        node.children.push_back(std::move(child));
    }
    return node;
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
    camera.attachments.emplace_back(
        Camera{Canvas2D{size, static_cast<float>(view.zoom)},
               space.edge_policy == compiled::WorldPresentationEdgePolicy::Contain
                   ? std::optional{space.bounds.value_or(
                         compiled::WorldPresentationRect{0, 0, space.size.x, space.size.y})}
                   : std::nullopt});
    stage.outputs.push_back(
        {{{}, {camera.id}},
         ViewportOutput{.admits_input = exploration, .visible = room.output_visible}});
    stage.nodes.push_back(std::move(camera));

    auto background = make_node("background", PresentationPlane::WorldBackground);
    Rect background_bounds = full;
    Rect background_uv{0, 0, 1, 1};
    if (source.background) {
        const auto& value = *source.background;
        if (value.color && (value.asset || value.material)) {
            // A fitted raster can leave margins. Keep its full-canvas fill on a
            // separate node so the playback target has just one drawable.
            auto fill = make_node("desired-background-fill", PresentationPlane::WorldBackground);
            visual(fill, {}, {}, full, parse_color(*value.color));
            stage.nodes.push_back(std::move(fill));
        } else if (value.color) {
            visual(background, {}, {}, full, parse_color(*value.color));
        }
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
        bind_material_parameters(background, source.publication, value.material_owner,
                                 stage_background_material());
    }
    for (const auto& hotspot : geometry.hotspots) {
        const auto resolved =
            std::ranges::find_if(source.publication.hotspots, [&](const auto& entry) {
                const auto* ref = std::get_if<compiled::RoomHotspotRef>(&entry.ref);
                return ref && ref->hotspot_id == hotspot.id;
            });
        add_region(background, hotspot.id, &hotspot.shape, background_bounds, hotspot.input_order,
                   exploration && source.background &&
                       (source.background->asset || source.background->material) &&
                       resolved != source.publication.hotspots.end() &&
                       resolved->condition_eligible && resolved->target_available,
                   std::nullopt, background_uv);
        if (room.bounded_geometry)
            std::get<InputRegion>(background.attachments.back()).room_authoring_hotspot =
                hotspot.id;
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
        if (room.bounded_geometry)
            if (const auto found = geometry.authoring_environments.find(environment.instance);
                found != geometry.authoring_environments.end())
                node.room_authoring_target = found->second;
        visual(node, environment.visual ? environment.visual : image(environment.asset),
               material(catalog, environment.material, environment.material_parameters,
                        environment.material_texture_overrides),
               bounds, Color{1, 1, 1, static_cast<float>(environment.opacity)});
        bind_material_parameters(node, source.publication, environment.owner,
                                 stage_environment_material(environment.instance));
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
        if (room.bounded_geometry)
            if (const auto* key = std::get_if<RoomPropPresentationKey>(&prop.key)) {
                node.room_authoring_target = key->prop;
                if (prop.placement)
                    node.room_authoring_placement = prop.placement->placement_id;
            }
        visual(node, image(prop.asset),
               material(catalog, prop.material, prop.material_parameters,
                        prop.material_texture_overrides),
               *node.canvas_bounds);
        bind_material_parameters(node, source.publication, prop.owner,
                                 stage_prop_material(prop.key));
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& entry : source.interactables) {
        auto node = make_node(interactable_id(entry), entry.plane, entry.order, entry.visible);
        const Rect bounds = canvas_rect(entry.bounds, size);
        node.canvas_bounds = bounds;
        if (room.bounded_geometry && entry.occurrence)
            if (const auto* id = std::get_if<RoomInteractableEntryId>(&*entry.occurrence)) {
                node.room_authoring_target = *id;
                node.room_authoring_placement = entry.placement.placement_id;
            }
        const auto* definition = catalog.interactable_presentation
                                     ? catalog.interactable_presentation(entry.interactable)
                                     : nullptr;
        const auto parameters = definition
                                    ? definition->material_parameters
                                    : std::vector<compiled::MaterialApplicationParameterOverride>{};
        visual(node, entry.visual,
               material(catalog, entry.material, parameters, entry.material_texture_overrides),
               bounds);
        bind_material_parameters(node, source.publication, entry.material_owner,
                                 stage_interactable_material(entry));
        if (definition) {
            for (const auto& region : definition->input_regions) {
                if (definition->mesh ||
                    !std::holds_alternative<compiled::RectHotspotShape>(region.shape))
                    continue;
                const auto resolved =
                    std::ranges::find_if(source.publication.hotspots, [&](const auto& candidate) {
                        const auto* ref =
                            std::get_if<compiled::InteractableHotspotRef>(&candidate.ref);
                        return ref && ref->interactable == entry.interactable &&
                               ref->hotspot_id == region.id &&
                               candidate.interactable_occurrence == entry.occurrence;
                    });
                const bool admits =
                    exploration && entry.visible && entry.enabled &&
                    resolved != source.publication.hotspots.end() && resolved->condition_eligible &&
                    resolved->target_available &&
                    !std::holds_alternative<compiled::NoHotspotTarget>(region.target);
                node.attachments.emplace_back(
                    lower_interactable_input_region(region, bounds, admits));
            }
        }
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& actor : source.actors)
        stage.nodes.push_back(lower_actor(catalog, source, actor, size, logical, world_per_pixel,
                                          room.origins, room.bounded_geometry != nullptr));
    for (const auto& anchor : geometry.anchors) {
        auto node = make_node(qualified("anchor", anchor.id));
        node.canvas_bounds = canvas_rect(anchor.bounds, size);
        if (room.bounded_geometry)
            node.room_authoring_target = anchor.id;
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& placement : geometry.placements) {
        auto node = make_node(qualified("placement", placement.id));
        node.canvas_bounds = canvas_rect(placement.bounds, size);
        node.authoring_layout_placeholder = placement.presentation.layout.has_value();
        if (room.bounded_geometry)
            node.room_authoring_target = placement.id;
        stage.nodes.push_back(std::move(node));
    }
    for (const auto& overlay : room.overlays) {
        const auto definition = std::ranges::find_if(
            geometry.overlays, [&](const auto& value) { return value.id == overlay.overlay; });
        // Room overlays are screen Layouts; their Layout mount is still a non-spatial scope.
        auto node = make_node(
            qualified("overlay", overlay.overlay), PresentationPlane::WorldOverlay,
            definition == geometry.overlays.end() ? 0 : definition->order, overlay.visible);
        if (room.bounded_geometry)
            node.room_authoring_target = overlay.overlay;
        stage.nodes.push_back(std::move(node));
    }
    return stage;
}

} // namespace

Result<StageOccurrences, Diagnostics>
RoomStageProjection::prepare(const StageOccurrences& previous, const CompiledProject& project,
                             const runtime::RuntimeWorld& world, const SessionState& state,
                             const std::vector<RoomStageSource>& rooms,
                             const SpatialDefinitions& authored,
                             const CompositionDesiredInputs& composition_inputs,
                             std::span<const DesiredMountedStage> desired_mounts)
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
            } else if (const auto* selected = std::get_if<compiled::AnimationVisual>(&visual)) {
                if (const auto* animation = project.find_animation(selected->animation))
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
        },
        [&](Stage& stage) { bind_property_inputs(project, state, stage); },
        [&](const StageMountKey& mount, const StageOutputKey& output) {
            return state.selected_stage_camera(mount, output);
        }};
    return prepare(previous, catalog, rooms, authored, composition_inputs, desired_mounts);
}

Result<StageOccurrences, Diagnostics>
RoomStageProjection::prepare(const StageOccurrences& previous, const RoomStageCatalog& catalog,
                             const std::vector<RoomStageSource>& rooms,
                             const SpatialDefinitions& authored,
                             const CompositionDesiredInputs& composition_inputs,
                             std::span<const DesiredMountedStage> desired_mounts)
{
    std::vector<StageMount> mounts;
    std::map<StageMountKey, Stage> resolved;
    std::map<StageNodeKey, StageNodeKey> aliases;
    std::map<StageMountKey, std::vector<StageMountKey>> mount_aliases;
    std::map<StageNodeKey, std::vector<StageMaterialSelector>> selectors;
    std::map<StageNodeKey, StageSemanticBinding> bindings;
    struct InheritedCameraBinding {
        InheritedStageCamera value;
        // Set for a handoff that has to preserve the outgoing Camera position.
        const StageDesiredState* handoff = nullptr;
    };
    std::map<StageMountKey, InheritedCameraBinding> inherited_cameras;
    struct RegionBinding {
        StageNodeKey node;
        InputRegionId region;
        std::optional<compiled::ResolvedHotspotTarget> target;
        bool admits_input;
    };
    std::vector<RegionBinding> region_bindings;
    for (const auto& room : rooms) {
        const auto* current = std::get_if<CurrentRoomPresentationOwner>(&room.owner);
        const bool exploration = current != nullptr && room.output_visible;
        if ((current && current->room != room.room) ||
            (room.room && !room.definition && !room.bounded_geometry) ||
            (!current && !std::holds_alternative<ScenePresentationOwner>(room.owner) &&
             !std::holds_alternative<SessionPresentationOwner>(room.owner) &&
             !((room.bounded_geometry || !room.room) &&
               std::holds_alternative<ShellPresentationOwner>(room.owner))))
            return Result<StageOccurrences, Diagnostics>::failure(
                {Diagnostic{.code = "spatial.invalid_room_owner",
                            .message = "Room Stage requires its Current Room or Scene invocation "
                                       "owner and Room definition"}});
        const auto* configured =
            room.room ? room_configuration_mounts(authored, *room.room, room.definition) : nullptr;
        if (room.mounts.empty() && !configured) {
            auto stage = lower_room(catalog, room, exploration);
            StageMountKey key{room.owner, identifier<StageMountSlotId>("default")};
            for (const auto& overlay : room.inherited_overlays)
                mount_aliases[key].push_back({overlay, key.slot});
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
            const auto bind = [&](const StageNodeAddress& address,
                                  const std::optional<PresentationOwner>& owner,
                                  const MaterialParameterTarget& occurrence) {
                if (!owner)
                    return;
                StageNodeKey selected{key, address};
                if (const auto alias = aliases.find(selected); alias != aliases.end())
                    selected = alias->second;
                selectors[selected].push_back({*owner, occurrence});
            };
            const auto& source = room.presentation;
            const auto bind_subject = [&](StageNodeAddress address, StageSemanticBinding subject) {
                StageNodeKey selected{key, std::move(address)};
                if (const auto alias = aliases.find(selected); alias != aliases.end())
                    selected = alias->second;
                bindings.emplace(std::move(selected), std::move(subject));
            };
            for (const auto& actor : source.actors)
                bind_subject(stage_actor_address(actor.key),
                             StageCharacterBinding{actor.key, actor.character, actor.profile,
                                                   actor.room_placement});
            for (const auto& entry : source.interactables)
                bind_subject(stage_interactable_material(entry).address,
                             StageInteractableBinding{entry.interactable, entry.placement,
                                                      entry.occurrence, entry.enabled});
            for (const auto& environment : source.environments)
                bind_subject(stage_environment_material(environment.instance).address,
                             environment.instance);
            for (const auto& prop : source.props)
                bind_subject(stage_prop_material(prop.key).address, StagePropBinding{});
            if (source.background && source.background->material)
                bind(stage_background_material().address, source.background->material_owner,
                     stage_background_material());
            for (const auto& actor : source.actors)
                for (const auto& layer : actor.layers)
                    if (layer.material) {
                        const auto occurrence = stage_actor_material(actor.key, layer.id);
                        bind(occurrence.address, actor.material_owner, occurrence);
                    }
            for (const auto& prop : source.props)
                if (prop.material) {
                    const auto occurrence = stage_prop_material(prop.key);
                    bind(occurrence.address, prop.owner, occurrence);
                }
            for (const auto& environment : source.environments) {
                const auto occurrence = stage_environment_material(environment.instance);
                bind(occurrence.address, environment.owner, occurrence);
            }
            for (const auto& interactable : source.interactables) {
                if (!interactable.material)
                    continue;
                const auto address = stage_interactable_material(interactable).address;
                bind(address, interactable.material_owner,
                     stage_interactable_material(interactable));
                bind(address, interactable.material_owner,
                     InteractableMaterialOccurrence{interactable.interactable});
                if (interactable.material_definition)
                    bind(address, room.owner,
                         InteractableDefinitionMaterialOccurrence{
                             *interactable.material_definition});
            }
            mounts.push_back({key, stage.id});
            resolved.emplace(std::move(key), std::move(stage));
        } else {
            const auto& slots = room.mounts.empty() ? *configured : room.mounts;
            for (const auto& mount : slots) {
                auto key = normalize_configured_room_mount(authored, room.owner, mount);
                if (room.room) {
                    for (const auto& binding : mount.region_bindings) {
                        auto target = std::visit(
                            [&](const auto& value)
                                -> std::optional<compiled::ResolvedHotspotTarget> {
                                using T = std::decay_t<decltype(value)>;
                                if constexpr (std::is_same_v<T, compiled::NoHotspotTarget>)
                                    return std::nullopt;
                                else if constexpr (std::is_same_v<
                                                       T, compiled::HotspotOwnerFeatureTarget>)
                                    return compiled::InteractionSubject{
                                        compiled::FeatureInteractionSubject{
                                            RoomFeatureRef{*room.room, value.feature_id}}};
                                else if constexpr (std::is_same_v<T,
                                                                  compiled::HotspotSubjectTarget>)
                                    return value.subject;
                                else
                                    return compiled::RoomExitRef{*room.room, value.exit_id};
                            },
                            binding.target);
                        bool admits = exploration && target.has_value();
                        if (admits)
                            if (const auto* subject =
                                    std::get_if<compiled::InteractionSubject>(&*target)) {
                                const auto policy =
                                    std::ranges::find(room.reachability, *subject,
                                                      &ResolvedSubjectReachability::subject);
                                admits = policy != room.reachability.end() &&
                                         !std::holds_alternative<compiled::VisualOnlyReachability>(
                                             policy->policy);
                            }
                        region_bindings.push_back(
                            {{key, binding.node}, binding.region, std::move(target), admits});
                    }
                }
                if (key.owner != room.owner)
                    mount_aliases[key].push_back({room.owner, mount.slot});
                for (const auto& overlay : room.inherited_overlays)
                    mount_aliases[key].push_back({overlay, mount.slot});
                const auto reset =
                    std::holds_alternative<ContinuousStagePresentationOwner>(key.owner)
                        ? room.continuous_reset
                        : std::nullopt;
                mounts.push_back({key, mount.stage, reset, StageMountKey{room.owner, mount.slot}});
                const auto draft =
                    std::ranges::find(room.stage_drafts, mount.slot, &RoomStageResolveDraft::slot);
                const auto committed_mount =
                    room.room ? std::optional{normalize_configured_room_mount(
                                    authored, RoomPresentationOwner{*room.room}, mount)}
                              : std::nullopt;
                const auto committed_drop =
                    [&](const ResolvedRoomInteractable& state) -> const StageRootDropPlacement* {
                    return committed_mount && state.stage_drop &&
                                   state.stage_drop->mount_key == *committed_mount
                               ? &*state.stage_drop
                               : nullptr;
                };
                const bool has_drops =
                    std::ranges::any_of(room.presentation.stage_drops, [&](const auto& state) {
                        return committed_drop(state) != nullptr;
                    });
                const bool primary_mount = &mount == &slots.front();
                if (!exploration || !room.output_visible || mount.camera || has_drops ||
                    !mount.slot_claims.empty() || draft != room.stage_drafts.end() ||
                    primary_mount ||
                    std::holds_alternative<ContinuousStagePresentationOwner>(key.owner)) {
                    const auto found = authored.stages.find(mount.stage);
                    if (found == authored.stages.end())
                        continue;
                    auto stage = found->second;
                    if (catalog.bind_inputs)
                        catalog.bind_inputs(stage);
                    // Room-facing focus addresses survive the atomic Stage cutover.
                    // Qualify aliases with the declaring Room mount, even when the
                    // occurrence itself belongs to a continuous Stage.
                    if (room.room && stage.space == StageSpace::Canvas2D) {
                        const StageMountKey room_key{room.owner, mount.slot};
                        for (const auto& claim : mount.slot_claims)
                            aliases.emplace(
                                StageNodeKey{
                                    room_key,
                                    {{}, {stage_semantic_node("placement", claim.placement)}}},
                                StageNodeKey{key, {{}, claim.node}});
                        const auto anchors = [&](const auto& self,
                                                 const std::vector<StageNode>& nodes,
                                                 StageNodePath parent) -> void {
                            for (const auto& node : nodes) {
                                auto path = parent;
                                path.push_back(node.id);
                                if (node.anchor)
                                    if (const auto id = RoomAnchorId::create(node.id.text()); id)
                                        aliases.emplace(
                                            StageNodeKey{
                                                room_key,
                                                {{}, {stage_semantic_node("anchor", id.value())}}},
                                            StageNodeKey{key, {{}, path}});
                                self(self, node.children, std::move(path));
                            }
                        };
                        anchors(anchors, stage.nodes, {});
                    }

                    // Scene/Dialogue-scoped desired occurrences are not part of
                    // the authored Stage. Project them into the primary Canvas
                    // without mutating the Stage definition or duplicating its
                    // claimed Interactables and cast.
                    if (primary_mount && stage.space == StageSpace::Canvas2D) {
                        PresentationLoweringDraft overlay = room.presentation;
                        overlay.interactables.clear();
                        overlay.stage_drops.clear();
                        std::erase_if(overlay.actors, [](const auto& actor) {
                            return actor.room_placement.has_value();
                        });
                        std::erase_if(overlay.props,
                                      [](const auto& prop) { return prop.placement.has_value(); });
                        if (!room.background_override)
                            overlay.background.reset();
                        RoomStageGeometry no_geometry{};
                        // The view is borrowed; construct a separate source for
                        // the temporary, already resolved override draft.
                        const RoomStageSource source{
                            room.owner, room.room,           room.definition, overlay,     {},
                            {},         room.output_visible, room.origins,    &no_geometry};
                        auto projected = lower_room(catalog, source, false);
                        if (room.background_override) {
                            const auto hide_background =
                                [&](const auto& self, std::vector<StageNode>& nodes) -> void {
                                for (auto& authored_node : nodes) {
                                    if (authored_node.canvas.plane ==
                                        PresentationPlane::WorldBackground)
                                        authored_node.visible = false;
                                    self(self, authored_node.children);
                                }
                            };
                            hide_background(hide_background, stage.nodes);
                        }
                        for (auto& node : projected.nodes) {
                            if (node.id.text() == "camera")
                                continue;
                            if (node.id.text() == "background") {
                                if (!room.background_override)
                                    continue;
                                node.id = identifier<StageNodeId>("desired-background");
                            }
                            if (std::ranges::any_of(stage.nodes, [&](const auto& existing) {
                                    return existing.id == node.id;
                                }))
                                return Result<StageOccurrences, Diagnostics>::failure(
                                    {Diagnostic{.code = "spatial.overlay_node_collision",
                                                .message = "Desired occurrence conflicts with an "
                                                           "authored Stage node"}});
                            stage.nodes.push_back(std::move(node));
                        }
                        for (const auto& actor : overlay.actors) {
                            const auto address = stage_actor_address(actor.key);
                            bindings.emplace(StageNodeKey{key, address},
                                             StageCharacterBinding{actor.key, actor.character,
                                                                   actor.profile,
                                                                   actor.room_placement});
                            for (const auto& layer : actor.layers)
                                if (actor.material_owner && layer.material) {
                                    const auto occurrence =
                                        stage_actor_material(actor.key, layer.id);
                                    selectors[{key, occurrence.address}].push_back(
                                        {*actor.material_owner, occurrence});
                                }
                        }
                        for (const auto& prop : overlay.props) {
                            const auto occurrence = stage_prop_material(prop.key);
                            bindings.emplace(StageNodeKey{key, occurrence.address},
                                             StagePropBinding{});
                            if (prop.material)
                                selectors[{key, occurrence.address}].push_back(
                                    {prop.owner, occurrence});
                        }
                        for (const auto& environment : overlay.environments) {
                            const auto occurrence =
                                stage_environment_material(environment.instance);
                            bindings.emplace(StageNodeKey{key, occurrence.address},
                                             environment.instance);
                            selectors[{key, occurrence.address}].push_back(
                                {environment.owner, occurrence});
                        }
                        if (room.background_override && overlay.background &&
                            overlay.background->material && overlay.background->material_owner) {
                            const StageNodeKey actual{
                                key, {{}, {identifier<StageNodeId>("desired-background")}}};
                            const auto occurrence = stage_background_material();
                            aliases.emplace(StageNodeKey{key, occurrence.address}, actual);
                            selectors[actual].push_back(
                                {*overlay.background->material_owner, occurrence});
                        }
                    }
                    if (primary_mount && stage.space == StageSpace::World3D) {
                        for (const auto& actor : room.presentation.actors) {
                            if (!actor.model || actor.room_placement)
                                continue;
                            const auto size = catalog.reference_size;
                            auto node = lower_actor(catalog, room.presentation, actor, size, size,
                                                    {1, 1}, room.origins, false);
                            if (std::ranges::find(stage.nodes, node.id, &StageNode::id) !=
                                stage.nodes.end())
                                return Result<StageOccurrences, Diagnostics>::failure({Diagnostic{
                                    .code = "spatial.overlay_node_collision",
                                    .message = "Character conflicts with an authored Stage node"}});
                            const StageNodeKey actual{key, {{}, {node.id}}};
                            aliases.emplace(StageNodeKey{key, stage_actor_address(actor.key)},
                                            actual);
                            bindings.emplace(actual,
                                             StageCharacterBinding{actor.key, actor.character,
                                                                   actor.profile, std::nullopt});
                            stage.nodes.push_back(std::move(node));
                        }
                    }
                    std::vector<const ResolvedRoomInteractable*> drops;
                    for (const auto& state : room.presentation.stage_drops)
                        drops.push_back(&state);
                    if (std::holds_alternative<ContinuousStagePresentationOwner>(key.owner))
                        for (const auto& sibling : room.shared_rooms)
                            for (const auto& state : sibling.presentation.stage_drops)
                                drops.push_back(&state);
                    for (const auto* drop : drops) {
                        const auto& state = *drop;
                        const auto* placement = committed_drop(state);
                        if (!placement)
                            continue;
                        const auto* definition =
                            catalog.interactable_presentation
                                ? catalog.interactable_presentation(state.interactable)
                                : nullptr;
                        if (!definition)
                            continue;
                        auto node = make_node(
                            stage_semantic_node("interactable-dynamic", state.interactable).text(),
                            PresentationPlane::WorldContent, placement->painter_order,
                            state.visible);
                        node.transform.position = placement->stage_position;
                        node.transform.rotation = placement->stage_rotation;
                        node.transform.scale = {placement->scale, placement->scale,
                                                placement->scale};
                        node.canvas.zpos = placement->zpos;
                        const auto application =
                            definition->material
                                ? std::optional{compiled::MaterialApplication{
                                      *definition->material, definition->material_parameters,
                                      definition->material_textures}}
                                : std::nullopt;
                        if (stage.space == StageSpace::World3D && definition->mesh) {
                            auto mesh = lower_interactable_mesh(*definition->mesh);
                            node.attachments.emplace_back(std::move(mesh));
                        } else if (definition->visual) {
                            const auto pixels = visual_size(catalog, definition->visual, {1, 1});
                            const auto extent = stage.space == StageSpace::Canvas2D
                                                    ? pixels
                                                    : Size{pixels.width / pixels.height, 1};
                            const Rect bounds{-extent.width / 2,
                                              stage.space == StageSpace::Canvas2D ? -extent.height
                                                                                  : 0,
                                              extent.width, extent.height};
                            node.canvas_bounds = bounds;
                            visual(node, definition->visual,
                                   stage.space == StageSpace::Canvas2D ? application : std::nullopt,
                                   bounds);
                        }
                        if (node.attachments.empty())
                            continue;
                        // Eligibility is resolved by RoomPresentationResolver, never by
                        // the renderer or an independent gameplay-state lookup.
                        const auto eligible = [&](const HotspotId& id) {
                            return exploration && state.enabled && state.visible &&
                                   std::ranges::any_of(
                                       room.presentation.publication.hotspots,
                                       [&](const auto& hotspot) {
                                           const auto* ref =
                                               std::get_if<compiled::InteractableHotspotRef>(
                                                   &hotspot.ref);
                                           return ref && ref->interactable == state.interactable &&
                                                  ref->hotspot_id == id &&
                                                  hotspot.interactable_occurrence ==
                                                      state.occurrence &&
                                                  hotspot.condition_eligible &&
                                                  hotspot.target_available;
                                       });
                        };
                        for (const auto& region : definition->input_regions) {
                            const auto target = std::ranges::find_if(
                                room.region_targets, [&](const auto& candidate) {
                                    return candidate.owner == state.interactable &&
                                           candidate.region == region.id;
                                });
                            const bool admits =
                                exploration && state.enabled && state.visible &&
                                (target != room.region_targets.end() ? target->admits_input
                                                                     : eligible(region.id));
                            std::optional<InputRegion> input;
                            if (stage.space == StageSpace::World3D && definition->mesh)
                                input = lower_world_interactable_input_region(
                                    region, *definition->mesh, state.interactable, admits);
                            else if (node.canvas_bounds &&
                                     std::holds_alternative<compiled::RectHotspotShape>(
                                         region.shape))
                                input = lower_interactable_input_region(region, *node.canvas_bounds,
                                                                        admits, stage.space);
                            if (input) {
                                if (!input->cursor)
                                    input->cursor = definition->cursor;
                                if (target != room.region_targets.end())
                                    input->target = target->target;
                                node.attachments.emplace_back(std::move(*input));
                            }
                        }
                        const StageNodeKey node_key{key, {{}, {node.id}}};
                        if (std::ranges::any_of(stage.nodes, [&](const auto& existing) {
                                return existing.id == node.id;
                            }))
                            return Result<StageOccurrences, Diagnostics>::failure({Diagnostic{
                                .code = "spatial.drop_node_collision",
                                .message = "Committed Drop node conflicts with an authored root"}});
                        bindings.emplace(
                            node_key, StageInteractableBinding{
                                          state.interactable, std::nullopt,
                                          DynamicRoomInteractableOccurrenceId{state.interactable},
                                          state.enabled});
                        stage.nodes.push_back(std::move(node));
                    }
                    if (draft != room.stage_drafts.end() && draft->stage == stage.id) {
                        const auto apply = [&](const auto& self, std::vector<StageNode>& nodes,
                                               StageNodePath parent) -> void {
                            for (auto& node : nodes) {
                                auto path = parent;
                                path.push_back(node.id);
                                if (const auto fields = draft->nodes.find(path);
                                    fields != draft->nodes.end()) {
                                    if (fields->second.visible)
                                        node.visible = *fields->second.visible;
                                    if (fields->second.position)
                                        node.transform.position = *fields->second.position;
                                    if (fields->second.rotation)
                                        node.transform.rotation = *fields->second.rotation;
                                    if (fields->second.scale)
                                        node.transform.scale = *fields->second.scale;
                                    if (fields->second.camera_lens)
                                        for (auto& attachment : node.attachments)
                                            if (auto* camera = std::get_if<Camera>(&attachment))
                                                set_camera_lens(camera->projection,
                                                                *fields->second.camera_lens);
                                    if (fields->second.light)
                                        for (auto& attachment : node.attachments)
                                            if (auto* light = std::get_if<Light>(&attachment))
                                                *light = *fields->second.light;
                                    for (auto& attachment : node.attachments)
                                        if (auto* source = std::get_if<AudioSource>(&attachment)) {
                                            static_cast<void>(apply_stage_audio(
                                                *source, fields->second.stage_audio));
                                            static_cast<void>(apply_stage_audio(
                                                *source, fields->second.room_audio));
                                        } else if (auto* emitter =
                                                       std::get_if<ParticleEmitter>(&attachment)) {
                                            if (fields->second.stage_particle_emitting)
                                                emitter->emitting =
                                                    *fields->second.stage_particle_emitting;
                                            if (fields->second.room_particle_emitting)
                                                emitter->emitting =
                                                    *fields->second.room_particle_emitting;
                                        }
                                    for (const auto* layer : {&fields->second.stage_inputs,
                                                              &fields->second.room_inputs})
                                        for (const auto& [name, value] : *layer)
                                            node.inputs.insert_or_assign(name, value);
                                    if (fields->second.model)
                                        for (auto& attachment : node.attachments)
                                            if (auto* model = std::get_if<Model>(&attachment);
                                                model && !model->character)
                                                *model = *fields->second.model;
                                }
                                self(self, node.children, std::move(path));
                            }
                        };
                        apply(apply, stage.nodes, {});
                    }
                    const auto lower_claims = [&](const RoomId& participant_room,
                                                  const RoomStageMount& participant,
                                                  const PresentationLoweringDraft& source,
                                                  bool local) {
                        for (const auto& claim : participant.slot_claims) {
                            auto* children = &stage.nodes;
                            StageNode* anchor = nullptr;
                            for (const auto& segment : claim.node) {
                                const auto found =
                                    std::ranges::find(*children, segment, &StageNode::id);
                                if (found == children->end()) {
                                    anchor = nullptr;
                                    break;
                                }
                                anchor = &*found;
                                children = &anchor->children;
                            }
                            if (!anchor)
                                continue;
                            const bool world = stage.space == StageSpace::World3D;
                            const auto size = catalog.reference_size;
                            const auto factor = world ? 1.0f / size.height : 1.0f;
                            const auto address = [&](const StageNodeId& id) {
                                auto path = claim.node;
                                path.push_back(id);
                                return StageNodeKey{key, {{}, std::move(path)}};
                            };
                            for (const auto& entry : source.interactables) {
                                if (entry.placement.room != participant_room ||
                                    entry.placement.placement_id != claim.placement)
                                    continue;
                                auto node = make_node(interactable_id(entry), entry.plane,
                                                      entry.order, entry.visible);
                                node.canvas = anchor->canvas;
                                const auto* definition =
                                    catalog.interactable_presentation
                                        ? catalog.interactable_presentation(entry.interactable)
                                        : nullptr;
                                const auto application = material(
                                    catalog, entry.material,
                                    definition
                                        ? definition->material_parameters
                                        : std::vector<
                                              compiled::MaterialApplicationParameterOverride>{},
                                    entry.material_texture_overrides);
                                auto bounds = anchor->canvas_bounds.value_or(Rect{
                                    0, 0,
                                    static_cast<float>(entry.bounds.width) * size.width * factor,
                                    static_cast<float>(entry.bounds.height) * size.height *
                                        factor});
                                if (world && definition && definition->mesh) {
                                    auto mesh = lower_interactable_mesh(*definition->mesh);
                                    mesh.material = application;
                                    node.attachments.emplace_back(std::move(mesh));
                                } else {
                                    visual(node, entry.visual, application, bounds);
                                    bind_material_parameters(node, source.publication,
                                                             entry.material_owner,
                                                             stage_interactable_material(entry));
                                }
                                if (definition)
                                    for (const auto& region : definition->input_regions) {
                                        const auto target = std::ranges::find_if(
                                            room.region_targets, [&](const auto& candidate) {
                                                return candidate.owner == entry.interactable &&
                                                       candidate.region == region.id;
                                            });
                                        const bool admits = exploration && entry.enabled &&
                                                            target != room.region_targets.end() &&
                                                            target->admits_input;
                                        auto input = world && definition->mesh
                                                         ? lower_world_interactable_input_region(
                                                               region, *definition->mesh,
                                                               entry.interactable, admits)
                                                         : lower_interactable_input_region(
                                                               region, bounds, admits, stage.space);
                                        if (target != room.region_targets.end())
                                            input.target = target->target;
                                        if (!input.cursor)
                                            input.cursor = definition->cursor;
                                        node.attachments.emplace_back(std::move(input));
                                    }
                                const auto actual = address(node.id);
                                bindings.emplace(actual, StageInteractableBinding{
                                                             entry.interactable, entry.placement,
                                                             entry.occurrence, entry.enabled});
                                if (local)
                                    aliases.emplace(
                                        StageNodeKey{key,
                                                     stage_interactable_material(entry).address},
                                        actual);
                                if (entry.material_owner && entry.material) {
                                    selectors[actual].push_back(
                                        {*entry.material_owner,
                                         stage_interactable_material(entry)});
                                    selectors[actual].push_back(
                                        {*entry.material_owner,
                                         InteractableMaterialOccurrence{entry.interactable}});
                                    if (entry.material_definition)
                                        selectors[actual].push_back(
                                            {*entry.material_owner,
                                             InteractableDefinitionMaterialOccurrence{
                                                 *entry.material_definition}});
                                }
                                anchor->children.push_back(std::move(node));
                            }
                            for (const auto& actor : source.actors) {
                                if (!actor.room_placement ||
                                    actor.room_placement->room != participant_room ||
                                    actor.room_placement->placement_id != claim.placement)
                                    continue;
                                auto node = lower_actor(catalog, source, actor, size, size,
                                                        {factor, factor}, nullptr, false);
                                if (!actor.model) {
                                    node.transform.position = {};
                                    if (world)
                                        node.transform.scale.y *= -1;
                                }
                                node.canvas = anchor->canvas;
                                const auto actual = address(node.id);
                                bindings.emplace(actual, StageCharacterBinding{
                                                             actor.key, actor.character,
                                                             actor.profile, actor.room_placement});
                                if (local)
                                    aliases.emplace(
                                        StageNodeKey{key, stage_actor_address(actor.key)}, actual);
                                for (std::size_t i = 0; i < node.children.size(); ++i) {
                                    auto layer_key = actual;
                                    layer_key.address.terminal.push_back(node.children[i].id);
                                    const auto occurrence =
                                        stage_actor_material(actor.key, actor.layers[i].id);
                                    if (local)
                                        aliases.emplace(StageNodeKey{key, occurrence.address},
                                                        layer_key);
                                    if (actor.material_owner && actor.layers[i].material)
                                        selectors[layer_key].push_back(
                                            {*actor.material_owner, occurrence});
                                }
                                anchor->children.push_back(std::move(node));
                            }
                        }
                    };
                    if (room.room)
                        lower_claims(*room.room, mount, room.presentation, true);
                    if (std::holds_alternative<ContinuousStagePresentationOwner>(key.owner))
                        for (const auto& sibling : room.shared_rooms)
                            if (const auto* participant = find_configured_continuous_mount(
                                    authored,
                                    room_configuration_mounts(authored, sibling.room,
                                                              sibling.configuration),
                                    stage.id))
                                lower_claims(sibling.room, *participant, sibling.presentation,
                                             false);
                    for (const auto& cast : room.stage_cast) {
                        if (cast.mount != mount.slot)
                            continue;
                        auto* children = &stage.nodes;
                        StageNode* anchor = nullptr;
                        for (const auto& segment : cast.node) {
                            const auto found =
                                std::ranges::find(*children, segment, &StageNode::id);
                            if (found == children->end()) {
                                anchor = nullptr;
                                break;
                            }
                            anchor = &*found;
                            children = &anchor->children;
                        }
                        if (!anchor)
                            continue;
                        const auto size = catalog.reference_size;
                        const bool world = stage.space == StageSpace::World3D;
                        const auto factor = world ? 1.0f / size.height : 1.0f;
                        auto node = lower_actor(catalog, room.presentation, cast.actor, size, size,
                                                {factor, factor}, nullptr, false);
                        if (!cast.actor.model) {
                            node.transform.position = {};
                            if (world)
                                node.transform.scale.y *= -1;
                        } else if (!stage.cast.empty()) {
                            Model* actor_model = nullptr;
                            for (auto& attachment : node.attachments)
                                if (auto* value = std::get_if<Model>(&attachment))
                                    actor_model = value;
                            if (actor_model && actor_model->playback_catalog) {
                                for (const auto& sibling : anchor->children) {
                                    if (!sibling.model_socket || !sibling.model_socket->cast)
                                        continue;
                                    if (ActorPresentationKey{stage_cast_actor_key(
                                            stage.id, *sibling.model_socket->cast)} !=
                                        cast.actor.key)
                                        continue;
                                    if (const auto resolved = resolve_model_socket_node(
                                            *actor_model, *sibling.model_socket)) {
                                        if (const auto ancestry = model_tracking_ancestry(
                                                *actor_model->playback_catalog, *resolved)) {
                                            actor_model->playback_catalog->socket_nodes.insert(
                                                *resolved);
                                            actor_model->playback_catalog
                                                ->gameplay_tracked_ancestors.insert(
                                                    ancestry->begin(), ancestry->end());
                                        }
                                    }
                                }
                            }
                        }
                        node.canvas = anchor->canvas;
                        for (auto& child : node.children)
                            child.canvas = anchor->canvas;
                        auto path = cast.node;
                        path.push_back(node.id);
                        const StageNodeKey actual{key, {{}, path}};
                        bindings.emplace(actual,
                                         StageCharacterBinding{cast.actor.key, cast.actor.character,
                                                               cast.actor.profile, std::nullopt});
                        aliases.emplace(StageNodeKey{key, stage_actor_address(cast.actor.key)},
                                        actual);
                        for (std::size_t i = 0; i < node.children.size(); ++i) {
                            auto layer_key = actual;
                            layer_key.address.terminal.push_back(node.children[i].id);
                            const auto occurrence =
                                stage_actor_material(cast.actor.key, cast.actor.layers[i].id);
                            aliases.emplace(StageNodeKey{key, occurrence.address}, layer_key);
                            if (cast.actor.material_owner && cast.actor.layers[i].material)
                                selectors[layer_key].push_back(
                                    {*cast.actor.material_owner, occurrence});
                        }
                        anchor->children.push_back(std::move(node));
                    }
                    if (exploration) {
                        const auto filter = [&](const auto& self,
                                                std::vector<StageNode>& nodes) -> void {
                            for (auto& node : nodes) {
                                for (auto& attachment : node.attachments) {
                                    auto* region = std::get_if<InputRegion>(&attachment);
                                    if (!region || !region->target)
                                        continue;
                                    if (const auto* subject =
                                            std::get_if<compiled::InteractionSubject>(
                                                &*region->target)) {
                                        const auto policy = std::ranges::find(
                                            room.reachability, *subject,
                                            &ResolvedSubjectReachability::subject);
                                        region->admits_input =
                                            region->admits_input &&
                                            policy != room.reachability.end() &&
                                            !std::holds_alternative<
                                                compiled::VisualOnlyReachability>(policy->policy);
                                    } else {
                                        region->admits_input =
                                            region->admits_input &&
                                            std::get<compiled::RoomExitRef>(*region->target).room ==
                                                room.room;
                                    }
                                }
                                self(self, node.children);
                            }
                        };
                        filter(filter, stage.nodes);
                    }
                    std::optional<StageNodeAddress> camera;
                    if (mount.camera) {
                        const auto find_camera = [&](const auto& self,
                                                     const std::vector<StageNode>& nodes,
                                                     StageNodePath path) -> void {
                            for (const auto& node : nodes) {
                                auto child_path = path;
                                child_path.push_back(node.id);
                                if (node.id == *mount.camera &&
                                    std::ranges::any_of(node.attachments, [](const auto& a) {
                                        return std::holds_alternative<Camera>(a);
                                    }))
                                    camera = StageNodeAddress{{}, child_path};
                                self(self, node.children, std::move(child_path));
                            }
                        };
                        find_camera(find_camera, stage.nodes, {});
                    }
                    const auto prior =
                        std::ranges::find(previous.snapshot().stages, key, &MountedStage::key);
                    const bool continuous =
                        std::holds_alternative<ContinuousStagePresentationOwner>(key.owner);
                    const bool retained = continuous && prior != previous.snapshot().stages.end() &&
                                          prior->stage == stage.id && prior->reset == reset;
                    const auto select_drafted_camera = [&](StageOutput& output,
                                                           const StageOutputKey& output_key) {
                        if (draft == room.stage_drafts.end() || draft->stage != stage.id)
                            return;
                        if (const auto selected = draft->cameras.find(output_key);
                            selected != draft->cameras.end())
                            output.camera = {{}, selected->second};
                    };
                    bool primary_viewport = true;
                    for (auto& output : stage.outputs) {
                        // The primary viewport is handled below, after its inherited baseline.
                        if (const auto name = stage_output_name(output); !name.empty())
                            if (const auto id = StageOutputId::create(std::string(name)))
                                select_drafted_camera(output, {*id.value_if()});
                        if (auto* surface = std::get_if<SurfaceOutput>(&output.target))
                            surface->forward_input = surface->forward_input && exploration;
                        if (auto* viewport = std::get_if<ViewportOutput>(&output.target)) {
                            if (primary_viewport) {
                                if (camera)
                                    output.camera = *camera;
                                if (const auto* owner =
                                        std::get_if<ContinuousStagePresentationOwner>(&key.owner)) {
                                    InheritedCameraBinding inherited;
                                    const InheritedStageCameraRecord* record = nullptr;
                                    if (!camera && room.inherited_cameras)
                                        if (const auto found =
                                                room.inherited_cameras->find(owner->stage);
                                            found != room.inherited_cameras->end())
                                            record = &found->second;
                                    if (record) {
                                        inherited.value = record->value;
                                        output.camera = record->value.camera;
                                        if (record->visit != room.visit) {
                                            if (retained)
                                                inherited.handoff =
                                                    room.desired_transforms
                                                        ? room.desired_transforms
                                                        : &previous.snapshot().desired;
                                            else
                                                // Without the outgoing pose the offset has no
                                                // basis.
                                                inherited.value.position_offset.reset();
                                        }
                                    } else {
                                        inherited.value.camera = output.camera;
                                    }
                                    inherited_cameras.emplace(key, std::move(inherited));
                                }
                                // Resolution never changes the baseline that the next Room
                                // inherits.
                                select_drafted_camera(output, {});
                                primary_viewport = false;
                                if (primary_mount && room.camera_override &&
                                    room.presentation.camera &&
                                    stage.space == StageSpace::Canvas2D &&
                                    output.camera.composition_instances.empty()) {
                                    auto* nodes = &stage.nodes;
                                    StageNode* selected = nullptr;
                                    for (const auto& id : output.camera.terminal) {
                                        const auto it =
                                            std::ranges::find(*nodes, id, &StageNode::id);
                                        if (it == nodes->end()) {
                                            selected = nullptr;
                                            break;
                                        }
                                        selected = &*it;
                                        nodes = &selected->children;
                                    }
                                    if (selected && output.camera.terminal.size() == 1) {
                                        const auto& space = room.presentation.camera->space;
                                        const auto view = resolve_canvas_camera_view(
                                            space, room.presentation.camera->view);
                                        selected->transform.position = {
                                            static_cast<float>(view.center.x - space.size.x / 2),
                                            static_cast<float>(view.center.y - space.size.y / 2),
                                            0};
                                        selected->transform.rotation = euler_yxz_degrees(
                                            {0, 0, static_cast<float>(view.rotation_degrees)});
                                        for (auto& attachment : selected->attachments)
                                            if (auto* lens = std::get_if<Camera>(&attachment))
                                                if (auto* canvas =
                                                        std::get_if<Canvas2D>(&lens->projection))
                                                    canvas->zoom = static_cast<float>(view.zoom);
                                    }
                                }
                            }
                            viewport->admits_input =
                                viewport->admits_input && exploration && room.output_visible;
                            viewport->visible = viewport->visible && room.output_visible;
                        }
                    }
                    resolved.emplace(std::move(key), std::move(stage));
                }
            }
        }
    }
    std::vector<const DesiredMountedStage*> ordered;
    for (const auto& mount : desired_mounts)
        ordered.push_back(&mount);
    std::ranges::sort(ordered, [](const auto* a, const auto* b) {
        return std::tie(a->order, a->mount_sequence) < std::tie(b->order, b->mount_sequence);
    });
    // Insert room-local mounts before Scene mounts; Session overlays are always last.
    const auto rank = [](const PresentationOwner& owner) {
        if (std::holds_alternative<SessionPresentationOwner>(owner))
            return 2;
        if (std::holds_alternative<ScenePresentationOwner>(owner))
            return 1;
        return 0;
    };
    for (const auto* desired : ordered) {
        const auto found = authored.stages.find(desired->stage);
        if (found == authored.stages.end())
            return Result<StageOccurrences, Diagnostics>::failure(
                {Diagnostic{.code = "spatial.missing_stage",
                            .message = "Unknown desired Stage: " + desired->stage.text()}});
        if (std::ranges::find(mounts, desired->key, &StageMount::key) != mounts.end())
            return Result<StageOccurrences, Diagnostics>::failure(
                {Diagnostic{.code = "spatial.duplicate_mount",
                            .message = "Desired Stage conflicts with an existing mount slot"}});
        auto stage = found->second;
        if (catalog.bind_inputs)
            catalog.bind_inputs(stage);
        const bool session = std::holds_alternative<SessionPresentationOwner>(desired->key.owner);
        for (auto& output : stage.outputs) {
            if (auto* surface = std::get_if<SurfaceOutput>(&output.target))
                surface->forward_input = surface->forward_input && desired->admits_input;
            auto* viewport = std::get_if<ViewportOutput>(&output.target);
            if (!viewport)
                continue;
            if (desired->bounds) {
                const auto& bounds = *desired->bounds;
                viewport->bounds = {static_cast<float>(bounds.x), static_cast<float>(bounds.y),
                                    static_cast<float>(bounds.width),
                                    static_cast<float>(bounds.height)};
            }
            viewport->visible = viewport->visible && desired->visible;
            viewport->admits_input =
                viewport->admits_input && desired->visible && desired->admits_input;
            viewport->miss_pass_through = session;
        }
        const auto before = std::ranges::find_if(mounts, [&](const auto& mount) {
            return rank(mount.key.owner) > rank(desired->key.owner);
        });
        mounts.insert(before, {desired->key, desired->stage});
        resolved.emplace(desired->key, std::move(stage));
    }
    if (catalog.selected_camera)
        for (auto& [key, stage] : resolved)
            for (const auto& output_key : stage_output_keys(stage.outputs))
                if (const auto* camera = catalog.selected_camera(key, output_key.key))
                    stage.outputs[output_key.index].camera = *camera;
    CompositionDesiredInputs mounted_inputs;
    for (const auto& [key, inputs] : composition_inputs)
        if (std::ranges::find(mounts, key.mount, &StageMount::key) != mounts.end())
            mounted_inputs.emplace(key, inputs);
    auto candidate =
        previous.prepare_with_composition_inputs(authored, mounts, resolved, mounted_inputs);
    if (candidate && !candidate.value_if()->snapshot().missing_surfaces.empty())
        return Result<StageOccurrences, Diagnostics>::failure(
            missing_surface_diagnostics(candidate.value_if()->snapshot()));
    if (candidate) {
        for (auto& binding : region_bindings)
            if (!candidate.value_if()->bind_region_target(
                    binding.node, binding.region, std::move(binding.target), binding.admits_input))
                return Result<StageOccurrences, Diagnostics>::failure({Diagnostic{
                    .code = "spatial.invalid_region_binding",
                    .message = "Room binding does not identify a mounted neutral Input Region"}});
        for (auto& [mount, inherited] : inherited_cameras) {
            auto preserved =
                inherited.handoff
                    ? candidate.value_if()->inherit_camera_position(
                          previous, mount, std::move(inherited.value), *inherited.handoff)
                    : candidate.value_if()->bind_inherited_camera(mount,
                                                                  std::move(inherited.value));
            if (!preserved)
                return Result<StageOccurrences, Diagnostics>::failure(std::move(preserved).error());
        }
        for (const auto& stage : candidate.value_if()->snapshot().stages) {
            const auto found = mount_aliases.find(stage.key);
            if (found == mount_aliases.end())
                continue;
            for (const auto& alias : found->second)
                for (const auto& node : stage.nodes)
                    aliases.emplace(StageNodeKey{alias, node.key.address}, node.key);
        }
        candidate.value_if()->bind_operation_aliases(std::move(aliases));
        candidate.value_if()->bind_material_selectors(std::move(selectors));
        candidate.value_if()->bind_semantic_bindings(std::move(bindings));
    }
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
        const bool continuous =
            std::holds_alternative<ContinuousStagePresentationOwner>(stage.key.owner);
        if ((!owner || owner->room != *metadata.current_room) && !continuous)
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
                        return owner && ref.room == owner->room &&
                               node->key.address.terminal.front().text() == "background";
                    } else {
                        if (hotspot.interactable_placement &&
                            hotspot.interactable_placement->room != *metadata.current_room)
                            return false;
                        return hotspot_node_id(ref, hotspot) == node->key.address.terminal.front();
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
    if (metadata.current_room && metadata.mode == PresentationRuntimeMode::Room)
        for (const auto& stage : stages.stages) {
            const auto* owner = std::get_if<CurrentRoomPresentationOwner>(&stage.key.owner);
            if ((!owner || owner->room != *metadata.current_room) &&
                !std::holds_alternative<ContinuousStagePresentationOwner>(stage.key.owner))
                continue;
            if (!std::ranges::any_of(stage.outputs, [](const auto& output) {
                    const auto* viewport = std::get_if<ViewportOutput>(&output.target);
                    return viewport && viewport->visible && viewport->admits_input;
                }))
                continue;
            const auto node =
                std::ranges::find(stage.nodes, hit.node, &MountedStageNode::occurrence);
            if (node == stage.nodes.end() || !stage_node_visible(stage, *node))
                continue;
            for (const auto& attachment : node->attachments)
                if (const auto* region = std::get_if<InputRegion>(&attachment);
                    region && region->id == hit.region && region->admits_input && region->target)
                    return region->target;
        }
    const auto* hotspot = semantic_hotspot(stages, metadata, hit);
    return hotspot ? std::optional{hotspot->target} : std::nullopt;
}

Result<void, Diagnostics> RoomStageProjection::recompose(const CompiledProject& project,
                                                         const runtime::RuntimeWorld& world,
                                                         const SessionState& state,
                                                         const std::vector<RoomStageSource>& rooms,
                                                         const SpatialDefinitions& authored)
{
    auto candidate = prepare(m_occurrences, project, world, state, rooms, authored);
    if (!candidate)
        return Result<void, Diagnostics>::failure(std::move(candidate.error()));
    m_occurrences = std::move(candidate).value();
    return Result<void, Diagnostics>::success();
}

} // namespace noveltea::core
