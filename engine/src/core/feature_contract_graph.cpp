#include "noveltea/core/stage_motion.hpp"
#include "noveltea/core/feature_contract_graph.hpp"
#include "noveltea/core/rich_text.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <type_traits>

namespace noveltea::core {
namespace {

template<class T>
Result<T, Diagnostics> graph_error(std::string code, std::string message, std::string path = {})
{
    return Result<T, Diagnostics>::failure({Diagnostic{
        .code = std::move(code), .message = std::move(message), .json_pointer = std::move(path)}});
}

std::string dependency_text(const FeatureDependency& key)
{
    return std::visit([](const auto& id) { return id.text(); }, key);
}

FeatureDependency dependency(const FeatureResource& resource)
{
    return std::visit([](const auto& id) -> FeatureDependency { return id; }, resource);
}

std::optional<FeatureResource> resource(const FeatureDependency& key)
{
    return std::visit(
        [](const auto& id) -> std::optional<FeatureResource> {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, AssetId> || std::is_same_v<T, AnimationId> ||
                          std::is_same_v<T, MaterialId> || std::is_same_v<T, LayoutId> ||
                          std::is_same_v<T, FontFamilyId> || std::is_same_v<T, TextStyleId>)
                return FeatureResource{id};
            return std::nullopt;
        },
        key);
}

void append_mounts(std::vector<FeatureDependency>& roots, std::span<const StageMount> mounts)
{
    for (const auto& mount : mounts)
        roots.emplace_back(mount.stage);
}

void merge_closure(FeatureClosure& into, const FeatureClosure& from)
{
    into.reachable.insert(from.reachable.begin(), from.reachable.end());
    into.resources.insert(from.resources.begin(), from.resources.end());
    into.required_features.insert(from.required_features.begin(), from.required_features.end());
    into.explicit_region_masks.insert(from.explicit_region_masks.begin(),
                                      from.explicit_region_masks.end());
    into.region_highlight_masks.insert(from.region_highlight_masks.begin(),
                                       from.region_highlight_masks.end());
}

void append_composition_value(std::set<FeatureDependency>& edges, const CompositionValue& value)
{
    std::visit(
        [&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, AssetId> || std::is_same_v<T, AnimationId> ||
                          std::is_same_v<T, MaterialId> || std::is_same_v<T, MotionTrackId> ||
                          std::is_same_v<T, TextStyleId>)
                edges.emplace(item);
        },
        value);
}

void append_signal_values(std::set<FeatureDependency>& edges,
                          const CompositionSignalEmission& signal)
{
    for (const auto& [name, source] : signal.payload) {
        (void)name;
        if (const auto* value = std::get_if<CompositionValue>(&source))
            append_composition_value(edges, *value);
    }
}

void append_controller_dependencies(std::set<FeatureDependency>& edges,
                                    const StageControllerAttachment& controller)
{
    const auto append = [&](const auto& ids) { edges.insert(ids.begin(), ids.end()); };
    for (const auto* dependencies : {&controller.dependencies, &controller.inferred_dependencies}) {
        append(dependencies->assets);
        append(dependencies->models);
        append(dependencies->materials);
        append(dependencies->animations);
        append(dependencies->text_styles);
        append(dependencies->compositions);
        append(dependencies->audio);
        append(dependencies->stages);
    }
    if (controller.hud_layout)
        edges.insert(*controller.hud_layout);
    if (controller.activity_contract)
        for (const auto& [name, type] : controller.activity_contract->inputs)
            append(type.allowed_styles);
}

void append_visual_source(std::set<FeatureDependency>& edges, const compiled::Visual& source)
{
    std::visit(
        [&](const auto& visual) {
            using V = std::decay_t<decltype(visual)>;
            if constexpr (std::is_same_v<V, compiled::ImageVisual>)
                edges.insert(visual.image);
            else if constexpr (std::is_same_v<V, compiled::VideoVisual>) {
                edges.insert(visual.video);
                if (visual.transparency.mode == compiled::VideoTransparencyMode::ExternalMask &&
                    visual.transparency.mask)
                    edges.insert(*visual.transparency.mask);
            } else
                edges.insert(visual.animation);
        },
        source);
}

template<class Entry, class StageNodeType>
void collect_node(Entry& entry, const StageNodeType& node, const Transform& transform,
                  const std::map<AnimationId, std::set<AssetId>>& animation_mask_images,
                  const std::map<MessageId, std::set<AssetId>>& text_icon_assets)
{
    for (const auto& motion : node.motion)
        if (motion.track && motion.track->kind == MotionTrackRefKind::Record)
            entry.edges.insert(motion.track->id);
    if (transform.billboard != Billboard::None)
        entry.requires_spatial_3d = true;
    const auto material_edges = [&](const auto& material) {
        if (!material)
            return;
        entry.edges.insert(material->material);
        for (const auto& texture : material->textures)
            entry.edges.insert(texture.source);
    };
    material_edges(node.flatten_material);
    if constexpr (requires { node.canvas_layout; }) {
        if (node.canvas_layout)
            entry.edges.insert(node.canvas_layout->layout);
    }
    for (const auto& attachment : node.attachments) {
        std::visit(
            [&](const auto& feature) {
                using T = std::decay_t<decltype(feature)>;
                if constexpr (std::is_same_v<T, Visual>) {
                    if (feature.source)
                        append_visual_source(entry.edges, *feature.source);
                    material_edges(feature.material);
                } else if constexpr (std::is_same_v<T, Mesh>) {
                    entry.requires_spatial_3d = true;
                    if (feature.texture)
                        entry.edges.insert(*feature.texture);
                    material_edges(feature.material);
                    if (feature.cast_shadows && !feature.transparent && feature.material)
                        entry.shadow_caster_materials.insert(feature.material->material);
                } else if constexpr (std::is_same_v<T, Model>) {
                    entry.requires_spatial_3d = true;
                    entry.requires_model_3d = true;
                    entry.requires_model_ozz |=
                        feature.playback_catalog
                            ? std::ranges::any_of(
                                  feature.playback_catalog->clips,
                                  [](const auto& clip) { return !clip.channels.empty(); })
                            : feature.ozz_clip_count > 0;
                    entry.edges.insert(feature.asset);
                    entry.requires_model_ozz |=
                        !feature.ik.empty() || feature.gaze_binding.has_value() ||
                        (feature.gaze &&
                         !std::holds_alternative<ModelGazeNone>(feature.gaze->target));
                    entry.requires_model_vrm |= !feature.ik.empty() || feature.gaze.has_value() ||
                                                feature.gaze_binding.has_value() ||
                                                !feature.expression_weights.empty();
                    for (const auto& clip : feature.initial_clips)
                        if (clip.clip_asset) {
                            entry.edges.insert(*clip.clip_asset);
                            entry.requires_model_vrm = true;
                            if (feature.playback_catalog) {
                                const auto& external = feature.playback_catalog->external_clips;
                                const auto found = external.find(*clip.clip_asset);
                                if (found != external.end() && clip.clip < found->second.size())
                                    entry.requires_model_ozz |=
                                        !found->second[clip.clip].channels.empty();
                            }
                        }
                    if (feature.character) {
                        for (const auto& clip : feature.character->clips)
                            if (clip.clip_asset)
                                entry.edges.insert(*clip.clip_asset);
                        entry.edges.insert(feature.character->gesture_libraries.begin(),
                                           feature.character->gesture_libraries.end());
                    }
                    for (const auto& [slot, image] : feature.textures) {
                        (void)slot;
                        entry.edges.insert(image);
                    }
                    for (const auto& [slot, override] : feature.material_overrides) {
                        (void)slot;
                        material_edges(override.application);
                        if (feature.cast_shadows && override.application &&
                            override.alpha_mode != ModelAlphaMode::Blend)
                            entry.shadow_caster_materials.insert(override.application->material);
                    }
                } else if constexpr (std::is_same_v<T, Camera>) {
                    if (!std::holds_alternative<Canvas2D>(feature.projection))
                        entry.requires_spatial_3d = true;
                } else if constexpr (std::is_same_v<T, InputRegion>) {
                    if (std::holds_alternative<InputBox>(feature.shape))
                        entry.requires_spatial_3d = true;
                    if (feature.alpha_mask) {
                        entry.edges.insert(*feature.alpha_mask);
                        if (feature.uses_explicit_mask_coverage())
                            entry.explicit_region_masks.insert(*feature.alpha_mask);
                    }
                    if (const auto mask = feature.highlight_mask())
                        entry.region_highlight_masks.insert(*mask);
                    else if (feature.has_highlight() && feature.sample_visual_alpha) {
                        const auto owner = input_region_highlight_owner(feature, node.attachments);
                        const auto source =
                            owner ? input_region_highlight_source(node.attachments[*owner])
                                  : std::nullopt;
                        const auto add_alpha = [&](const AssetId& asset) {
                            entry.edges.insert(asset);
                            entry.region_highlight_masks.insert(
                                {asset,
                                 {InputMaskMode::Alpha, feature.alpha_threshold, std::nullopt}});
                        };
                        if (source) {
                            if (const auto* image = std::get_if<compiled::ImageVisual>(&*source))
                                add_alpha(image->image);
                            else if (std::holds_alternative<compiled::AnimationVisual>(*source)) {
                                const auto& animation =
                                    std::get<compiled::AnimationVisual>(*source);
                                if (const auto found =
                                        animation_mask_images.find(animation.animation);
                                    found != animation_mask_images.end())
                                    for (const auto& asset : found->second)
                                        add_alpha(asset);
                            }
                        }
                    }
                    if (const auto* highlight =
                            std::get_if<compiled::MaterialHotspotHighlight>(&feature.highlight)) {
                        entry.edges.insert(highlight->material);
                        for (const auto& texture : highlight->material_textures)
                            entry.edges.insert(texture.source);
                    }
                    if (feature.signal)
                        append_signal_values(entry.edges, *feature.signal);
                } else if constexpr (std::is_same_v<T, AudioSource>) {
                    entry.edges.insert(feature.asset);
                } else if constexpr (std::is_same_v<T, SimulationAttachment>) {
                    entry.edges.insert(feature.material.material);
                    for (const auto& texture : feature.material.textures)
                        entry.edges.insert(texture.source);
                } else if constexpr (std::is_same_v<T, ParticleEmitter>) {
                    for (const auto* application :
                         {&feature.process_material, &feature.draw_material}) {
                        entry.edges.insert(application->material);
                        for (const auto& texture : application->textures)
                            entry.edges.insert(texture.source);
                    }
                } else if constexpr (std::is_same_v<T, Deformation>) {
                    if (feature.influence)
                        entry.edges.insert(feature.influence->image);
                } else if constexpr (std::is_same_v<T, Compositing>) {
                    if (feature.emission && feature.emission->mask)
                        entry.edges.insert(feature.emission->mask->image);
                    if (feature.mask && feature.mask->image())
                        entry.edges.insert(*feature.mask->image());
                } else if constexpr (std::is_same_v<T, StageText>) {
                    if (feature.style)
                        entry.edges.insert(*feature.style);
                    if (feature.content.markup == TextMarkup::ActiveText) {
                        if (const auto* literal =
                                std::get_if<InlineText>(&feature.content.source)) {
                            std::set<AssetId> icons;
                            append_rich_text_icon_assets(icons, literal->value);
                            entry.edges.insert(icons.begin(), icons.end());
                        } else if (const auto* message =
                                       std::get_if<MessageRef>(&feature.content.source)) {
                            if (const auto found = text_icon_assets.find(message->id);
                                found != text_icon_assets.end())
                                entry.message_icon_edges.insert(found->second.begin(),
                                                                found->second.end());
                        }
                    }
                } else if constexpr (std::is_same_v<T, DropSurface>) {
                    std::visit(
                        [&](const auto& geometry) {
                            using G = std::decay_t<decltype(geometry)>;
                            if constexpr (std::is_same_v<G, CanvasDropRegion> ||
                                          std::is_same_v<G, WorldDropPlane>) {
                                if (geometry.region.mask) {
                                    entry.edges.insert(*geometry.region.mask);
                                    entry.explicit_region_masks.insert(*geometry.region.mask);
                                }
                            }
                            if constexpr (std::is_same_v<G, CanvasDropRegion>) {
                                if (geometry.depth) {
                                    entry.edges.insert(geometry.depth->image);
                                    entry.explicit_region_masks.insert(geometry.depth->image);
                                }
                            } else {
                                entry.requires_spatial_3d = true;
                            }
                        },
                        feature.geometry);
                } else if constexpr (std::is_same_v<T, LayoutSurface>) {
                    entry.edges.insert(feature.layout);
                    material_edges(feature.material);
                } else if constexpr (std::is_same_v<T, StageControllerAttachment>) {
                    append_controller_dependencies(entry.edges, feature);
                    entry.requires_spatial_3d |= feature.requires_spatial_3d;
                }
            },
            attachment);
    }
}

const StageNode* local_target(const std::vector<StageNode>& roots, const StageNodePath& path)
{
    const StageNode* target = nullptr;
    auto* children = &roots;
    for (const auto& id : path) {
        const auto found = std::ranges::find(*children, id, &StageNode::id);
        if (found == children->end())
            return nullptr;
        target = &*found;
        children = &found->children;
    }
    return target;
}

Result<void, Diagnostics> validate_inline_tracks(const std::vector<MotionTrack>& tracks,
                                                 const std::vector<StageNode>& nodes,
                                                 std::span<const StageCastEntry> cast = {})
{
    std::set<MotionTrackId> ids;
    for (const auto& track : tracks) {
        if (!ids.insert(track.id).second)
            return graph_error<void>("motion.duplicate_track", "Duplicate inline Motion Track ID");
        const auto channels = motion_track_channels(track);
        if (!channels)
            return Result<void, Diagnostics>::failure(channels.error());
        for (const auto& channel : channels.value()) {
            const auto* target = local_target(nodes, channel.target);
            if (!target)
                return graph_error<void>("motion.missing_target",
                                         "Unknown local Motion Track target");
            if (is_avatar_motion_property(channel.property) &&
                std::ranges::none_of(
                    cast, [&](const auto& entry) { return entry.node == channel.target; })) {
                const Model* avatar = nullptr;
                for (const auto& attachment : target->attachments)
                    if (const auto* model = std::get_if<Model>(&attachment);
                        model && model->playback_catalog &&
                        model->playback_catalog->vrm_expression_keys)
                        avatar = model;
                if (!avatar)
                    return graph_error<void>(
                        "motion.avatar_target",
                        "Avatar Motion Track requires a VRM Model or a Stage cast anchor");
                if (channel.property == MotionProperty::CharacterExpression &&
                    !avatar->playback_catalog->vrm_expression_keys->contains(channel.parameter))
                    return graph_error<void>("motion.expression_target",
                                             "Unknown VRM Expression '" + channel.parameter + "'");
            }
            if (channel.property == MotionProperty::TextReveal &&
                std::ranges::none_of(target->attachments, [](const auto& attachment) {
                    return std::holds_alternative<StageText>(attachment);
                }))
                return graph_error<void>("motion.text_reveal_target",
                                         "textReveal requires a Stage Text attachment");
            if (!supports_motion_channel(target->attachments, target->flatten, channel)) {
                auto [code, message] = attachment_motion_error(channel.property);
                return graph_error<void>(std::move(code), std::move(message));
            }
        }
        std::map<const StageNode*, std::size_t> targets;
        auto resolved = validate_model_motion_targets(
            track,
            [&](const MotionChannel& channel)
                -> std::optional<std::pair<std::size_t, std::uint32_t>> {
                const auto* target = local_target(nodes, channel.target);
                if (!target)
                    return std::nullopt;
                for (const auto& attachment : target->attachments)
                    if (const auto* model = std::get_if<Model>(&attachment))
                        if (const auto node = model->resolve_motion_channel(channel))
                            return std::pair{
                                targets.try_emplace(target, targets.size()).first->second, *node};
                return std::nullopt;
            });
        if (!resolved)
            return resolved;
        for (const auto& clip : motion_track_clips(track)) {
            if (std::ranges::any_of(cast,
                                    [&](const auto& entry) { return entry.node == clip.target; }))
                continue;
            const auto* target = local_target(nodes, clip.target);
            if (!target)
                continue;
            for (const auto& attachment : target->attachments)
                if (const auto* model = std::get_if<Model>(&attachment)) {
                    const auto request = resolve_motion_model_clip(*model, clip, clip.weight);
                    if (!request)
                        return Result<void, Diagnostics>::failure({request.error()});
                }
        }
    }
    return Result<void, Diagnostics>::success();
}

} // namespace

FeatureResources
compiled_feature_resources(std::span<const compiled::AssetResource> assets,
                           std::span<const compiled::AnimationResource> animations,
                           std::span<const compiled::LayoutResource> layouts,
                           std::span<const compiled::MaterialInterfaceResource> materials,
                           const compiled::Typography& typography)
{
    FeatureResources result;
    for (const auto& asset : assets) {
        auto& edges = result[asset.id];
        if (asset.model_spawn)
            for (const auto& scene : asset.model_spawn->scenes) {
                for (const auto& [slot, image] : scene.model.textures) {
                    (void)slot;
                    if (std::ranges::find(edges, FeatureResource{image}) == edges.end())
                        edges.emplace_back(image);
                }
                const auto add = [&](FeatureResource resource) {
                    if (std::ranges::find(edges, resource) == edges.end())
                        edges.push_back(std::move(resource));
                };
                for (const auto& [slot, override] : scene.model.material_overrides) {
                    (void)slot;
                    if (override.application) {
                        add(override.application->material);
                        for (const auto& texture : override.application->textures)
                            add(texture.source);
                    }
                }
            }
    }
    for (const auto& material : materials) {
        auto& edges = result[material.id];
        for (const auto& asset : material.texture_assets)
            edges.emplace_back(asset);
    }
    for (const auto& animation : animations) {
        auto& edges = result[animation.id];
        for (const auto& motion : animation.motions) {
            for (const auto& frame : motion.frames)
                edges.emplace_back(frame.image);
            if (motion.video)
                edges.emplace_back(*motion.video);
        }
    }
    for (const auto& layout : layouts) {
        auto& edges = result[layout.id];
        for (const auto* source : {&layout.rml, &layout.rcss, &layout.lua})
            if (const auto* asset = std::get_if<compiled::AssetLayoutSource>(source))
                edges.emplace_back(asset->asset);
        for (const auto* dependencies :
             {&layout.dependencies.fonts, &layout.dependencies.images,
              &layout.dependencies.stylesheets, &layout.dependencies.data})
            for (const auto& asset : *dependencies)
                edges.emplace_back(asset);
        for (const auto& application : layout.dependencies.materials) {
            edges.emplace_back(application.material);
            for (const auto& texture : application.textures)
                edges.emplace_back(texture.source);
        }
    }
    const auto sys = FontFamilyId::create("sys").value();
    result.try_emplace(sys);
    for (const auto& [id, family] : typography.font_families) {
        auto& edges = result[id];
        edges.emplace_back(family.regular);
        for (const auto* face : {&family.bold, &family.italic, &family.bold_italic})
            if (*face)
                edges.emplace_back(**face);
    }
    for (const auto& [id, style] : typography.styles) {
        auto& edges = result[id];
        if (style.extends)
            edges.emplace_back(*style.extends);
        if (style.fields.font_family)
            edges.emplace_back(*style.fields.font_family);
        else if (!style.extends)
            edges.emplace_back(typography.default_font_family.value_or(sys));
        for (const auto& [locale, overrides] : style.locale_overrides) {
            (void)locale;
            if (overrides.font_family)
                edges.emplace_back(*overrides.font_family);
        }
        if (style.fields.material) {
            edges.emplace_back(style.fields.material->material);
            for (const auto& texture : style.fields.material->textures)
                edges.emplace_back(texture.source);
        }
        if (style.fields.speech_blip)
            edges.emplace_back(style.fields.speech_blip->asset);
        for (const auto& fallback : typography.fallback_font_stack)
            edges.emplace_back(fallback);
    }
    return result;
}

std::vector<FeatureDependency> compiled_typography_roots(const compiled::Typography& typography)
{
    std::vector<FeatureDependency> result;
    if (typography.default_font_family)
        result.emplace_back(*typography.default_font_family);
    if (typography.default_style)
        result.emplace_back(*typography.default_style);
    result.insert(result.end(), typography.fallback_font_stack.begin(),
                  typography.fallback_font_stack.end());
    // Compiled declarations survive export; their referenced faces must survive with them.
    for (const auto& [id, family] : typography.font_families) {
        (void)family;
        result.emplace_back(id);
    }
    for (const auto& [id, style] : typography.styles) {
        (void)style;
        result.emplace_back(id);
    }
    return result;
}

std::vector<MotionTrackId>
collect_scene_motion_track_roots(std::span<const compiled::SceneDefinition> scenes)
{
    std::set<MotionTrackId> roots;
    for (const auto& scene : scenes) {
        for (const auto& instruction : scene.program.instructions) {
            const auto* motion = std::get_if<compiled::StageMotionInstruction>(&instruction);
            if (motion && motion->track && motion->track->kind == MotionTrackRefKind::Record)
                roots.insert(motion->track->id);
        }
    }
    return {roots.begin(), roots.end()};
}

Result<std::vector<CompositionOverrideRoot>, Diagnostics>
collect_scene_composition_override_roots(const SpatialDefinitions& definitions,
                                         std::span<const compiled::SceneDefinition> scenes)
{
    std::vector<CompositionOverrideRoot> roots;
    for (const auto& scene : scenes) {
        for (const auto& instruction : scene.program.instructions) {
            const auto* cue = std::get_if<compiled::SetCompositionInputsInstruction>(&instruction);
            if (!cue)
                continue;
            const auto path = "/scenes/" + scene.identity.id.text() + "/program/" + cue->id.text();
            std::set<CompositionId> targets;
            auto collect = [&](const RoomId& room) {
                if (const auto* node = find_public_composition_mount(
                        definitions, room, cue->target.slot, cue->target.address))
                    targets.insert(*node->composition);
            };
            if (cue->owner == compiled::ScenePresentationOwner::Invocation) {
                if (const auto* staged = std::get_if<compiled::StagedRoomSceneStage>(&scene.stage))
                    collect(staged->room);
            } else if (cue->owner == compiled::ScenePresentationOwner::ActiveRoom) {
                for (const auto& [room, mounts] : definitions.room_mounts) {
                    (void)mounts;
                    collect(room);
                }
            }
            if (targets.empty())
                return graph_error<std::vector<CompositionOverrideRoot>>(
                    "composition.invalid_desired_target",
                    "Scene cue must address a public Composition mount", path);
            std::set<std::string> cleared;
            for (const auto& name : cue->clear) {
                if (!cleared.insert(name).second || cue->set.contains(name))
                    return graph_error<std::vector<CompositionOverrideRoot>>(
                        "composition.conflicting_override",
                        "Duplicate or conflicting cleared Composition input", path);
            }
            for (const auto& target : targets) {
                const auto composition = definitions.compositions.find(target);
                if (composition == definitions.compositions.end())
                    return graph_error<std::vector<CompositionOverrideRoot>>(
                        "composition.invalid_desired_target", "Unknown Composition mount contract",
                        path);
                for (const auto& name : cleared)
                    if (!composition->second.contract.inputs.contains(name))
                        return graph_error<std::vector<CompositionOverrideRoot>>(
                            "composition.unknown_override_input",
                            "Unknown cleared Composition input: " + name, path);
                for (const auto& [name, value] : cue->set)
                    roots.push_back({target, name, value});
            }
        }
    }
    return Result<std::vector<CompositionOverrideRoot>, Diagnostics>::success(std::move(roots));
}

std::set<FeatureResource>
compiled_model_ozz_resources(std::span<const compiled::AssetResource> assets)
{
    std::set<FeatureResource> result;
    for (const auto& asset : assets) {
        if (asset.model_vrm && asset.model_vrm->has_bone_tracks)
            result.emplace(asset.id);
        if (asset.model_spawn && !asset.model_spawn->scenes.empty()) {
            const auto& model = asset.model_spawn->scenes.front().model;
            if (model.playback_catalog
                    ? std::ranges::any_of(model.playback_catalog->clips,
                                          [](const auto& clip) { return !clip.channels.empty(); })
                    : model.ozz_clip_count > 0)
                result.emplace(asset.id);
        }
    }
    return result;
}

std::set<FeatureResource>
compiled_model_vrm_resources(std::span<const compiled::AssetResource> assets,
                             std::span<const compiled::MaterialInterfaceResource> materials)
{
    std::set<FeatureResource> result;
    for (const auto& asset : assets)
        if (asset.model_vrm)
            result.emplace(asset.id);
    for (const auto& material : materials)
        if (material.requires_model_vrm)
            result.emplace(material.id);
    return result;
}

Result<FeatureContractGraph, Diagnostics> FeatureContractGraph::compile(
    const SpatialDefinitions& definitions, const FeatureResources& resources,
    std::span<const MotionTrackId> extra_motion_roots,
    std::span<const CompositionOverrideRoot> extra_composition_roots,
    const CompositionAssetKinds* assets, const std::set<FeatureResource>& spatial_3d_resources,
    std::span<const FeatureDependency> extra_resource_roots,
    std::span<const compiled::InteractableDefinition> interactables,
    std::span<const compiled::ArchetypeDefinition> archetypes,
    std::span<const compiled::SceneDefinition> scenes, const compiled::Localization* localization,
    const std::set<FeatureResource>& model_ozz_resources,
    std::span<const compiled::CharacterDefinition> characters,
    const std::set<FeatureResource>& model_vrm_resources)
{
    FeatureContractGraph graph;
    if (localization)
        for (const auto& catalog : localization->catalogs)
            for (const auto& message : catalog.entries) {
                std::set<AssetId> icons;
                append_rich_text_icon_assets(icons, message.value);
                if (message.pattern)
                    for (const auto& node : message.pattern->nodes)
                        if (node.kind == compiled::MessagePatternNodeKind::Text)
                            append_rich_text_icon_assets(icons, node.text);
                if (!icons.empty()) {
                    auto& target = graph.m_text_icon_assets[message.message_id];
                    target.insert(icons.begin(), icons.end());
                }
            }
    if (assets)
        graph.m_asset_kinds = *assets;
    const auto add_track_assets = [&](Node& node,
                                      const MotionTrack& track) -> Result<void, Diagnostics> {
        for (const auto& clip : motion_track_clips(track)) {
            if (assets) {
                const auto asset = assets->find(clip.asset);
                if (asset == assets->end() || asset->second != compiled::AssetKind::Model)
                    return graph_error<void>("motion.clip_asset",
                                             "Model Clip requires a Model Asset: " +
                                                 clip.asset.text());
            }
            node.edges.insert(clip.asset);
            node.requires_model_vrm = node.requires_model_ozz = true;
        }
        return Result<void, Diagnostics>::success();
    };
    std::vector<FeatureDependency> declared;
    for (const auto& [key, edges] : resources) {
        auto& node = graph.m_nodes[dependency(key)];
        node.requires_model_vrm = model_vrm_resources.contains(key);
        node.requires_spatial_3d = spatial_3d_resources.contains(key) || node.requires_model_vrm;
        node.requires_model_3d = node.requires_model_vrm;
        if (assets)
            if (const auto* asset = std::get_if<AssetId>(&key))
                if (const auto found = assets->find(*asset);
                    found != assets->end() && found->second == compiled::AssetKind::Model) {
                    node.requires_spatial_3d = true;
                    node.requires_model_3d = true;
                    node.requires_model_ozz = model_ozz_resources.contains(key);
                }
        for (const auto& edge : edges) {
            node.edges.insert(dependency(edge));
            if (const auto* animation = std::get_if<AnimationId>(&key))
                if (const auto* asset = std::get_if<AssetId>(&edge)) {
                    if (assets) {
                        const auto kind = assets->find(*asset);
                        if (kind == assets->end() || kind->second != compiled::AssetKind::Image)
                            continue;
                    }
                    graph.m_animation_mask_images[*animation].insert(*asset);
                }
        }
    }
    const auto add_interactable = [&](FeatureDependency key,
                                      const compiled::InteractableDefinition& definition) {
        if (definition.presentation.input_regions.empty() && !definition.presentation.mesh)
            return;
        auto& node = graph.m_nodes[key];
        StageNode region_node{.id = StageNodeId::create("interactable-regions").value()};
        if (definition.presentation.mesh)
            region_node.attachments.emplace_back(
                lower_interactable_mesh(*definition.presentation.mesh));
        else if (definition.presentation.visual)
            region_node.attachments.emplace_back(Visual{.source = definition.presentation.visual,
                                                        .material = std::nullopt,
                                                        .color = std::nullopt});
        for (const auto& region : definition.presentation.input_regions)
            region_node.attachments.emplace_back(
                definition.presentation.mesh
                    ? lower_world_interactable_input_region(region, *definition.presentation.mesh)
                    : lower_interactable_input_region(region, {0, 0, 1, 1}, false));
        collect_node(node, region_node, Transform{}, graph.m_animation_mask_images,
                     graph.m_text_icon_assets);
        declared.push_back(std::move(key));
    };
    for (const auto& definition : interactables)
        add_interactable(definition.identity.id, definition);
    for (const auto& archetype : archetypes)
        if (const auto* definition =
                std::get_if<compiled::InteractableDefinition>(&archetype.configuration))
            add_interactable(archetype.id, *definition);

    const auto character_profile_edges = [](const compiled::CharacterDefinition& character,
                                            const compiled::CharacterPresentationProfile& profile) {
        std::set<FeatureDependency> edges;
        const auto append_gesture_audio = [&](const auto& mapping) {
            for (const auto& cue : mapping.cues)
                if (const auto* audio = std::get_if<compiled::CharacterAudioGestureCue>(&cue))
                    edges.emplace(audio->asset);
        };
        if (!profile.model) {
            // Pose, Expression, Appearance and clip can all change after mounting,
            // so admit every layer source the profile can select.
            const auto append_textures = [&](const auto& textures) {
                for (const auto& texture : textures)
                    edges.emplace(texture.source);
            };
            const auto append_patches = [&](const auto& layers) {
                for (const auto& layer : layers) {
                    if (layer.visual.specified && layer.visual.value)
                        append_visual_source(edges, *layer.visual.value);
                    if (layer.material.specified && layer.material.value)
                        edges.emplace(*layer.material.value);
                    append_textures(layer.material_textures);
                }
            };
            for (const auto& pose : profile.poses)
                for (const auto& layer : pose.layers) {
                    if (layer.visual)
                        append_visual_source(edges, *layer.visual);
                    if (layer.material)
                        edges.emplace(*layer.material);
                    append_textures(layer.material_textures);
                }
            for (const auto& clip : profile.animation_clips)
                for (const auto& frame : clip.frames)
                    append_patches(frame.layers);
            const auto append_semantics = [&](const auto& semantics) {
                for (const auto& semantic : semantics)
                    for (const auto& mapping : semantic.profiles)
                        if (mapping.profile_id == profile.id)
                            append_patches(mapping.layers);
            };
            append_semantics(character.expressions);
            append_semantics(character.appearances);
            for (const auto& gesture : character.gestures)
                for (const auto& mapping : gesture.profiles)
                    if (mapping.profile_id == profile.id)
                        append_gesture_audio(mapping);
            return edges;
        }
        edges.emplace(profile.model->asset);
        for (const auto& pose : profile.poses)
            if (pose.model && pose.model->clip_asset)
                edges.emplace(*pose.model->clip_asset);
        for (const auto& idle : character.idles)
            for (const auto& mapping : idle.profiles)
                if (mapping.profile_id == profile.id && mapping.clip.clip_asset)
                    edges.emplace(*mapping.clip.clip_asset);
        const auto append_materials = [&](const compiled::CharacterModelMaterials& materials) {
            for (const auto& [slot, app] : materials) {
                (void)slot;
                edges.emplace(app.material);
                for (const auto& texture : app.textures)
                    edges.emplace(texture.source);
            }
        };
        append_materials(profile.model->material_overrides);
        const auto append_overrides = [&](const auto& semantic) {
            for (const auto& mapping : semantic.profiles)
                if (mapping.profile_id == profile.id && mapping.model) {
                    append_materials(mapping.model->material_overrides);
                    if (mapping.model->clip_asset)
                        edges.emplace(*mapping.model->clip_asset);
                }
        };
        for (const auto& expression : character.expressions)
            append_overrides(expression);
        for (const auto& appearance : character.appearances)
            append_overrides(appearance);
        for (const auto& gesture : character.gestures)
            for (const auto& mapping : gesture.profiles)
                if (mapping.profile_id == profile.id) {
                    if (mapping.model_clip && mapping.model_clip->clip_asset)
                        edges.emplace(*mapping.model_clip->clip_asset);
                    append_gesture_audio(mapping);
                }
        return edges;
    };
    const auto character_humanoid_features = [](Node& entry,
                                                const compiled::CharacterModelProfile& profile) {
        const bool gaze =
            profile.gaze && !std::holds_alternative<ModelGazeNone>(profile.gaze->target);
        const bool rig = gaze || profile.gaze_binding || !profile.ik.empty();
        entry.requires_model_vrm |= rig || profile.spring_wind.has_value();
        entry.requires_model_ozz |= rig;
    };
    const auto append_character_roots = [&](const compiled::CharacterDefinition& character) {
        for (const auto& profile : character.profiles) {
            const auto edges = character_profile_edges(character, profile);
            declared.insert(declared.end(), edges.begin(), edges.end());
            if (profile.model)
                if (const auto resource = graph.m_nodes.find(profile.model->asset);
                    resource != graph.m_nodes.end())
                    character_humanoid_features(resource->second, *profile.model);
        }
    };
    for (const auto& character : characters)
        append_character_roots(character);
    for (const auto& archetype : archetypes)
        if (const auto* character =
                std::get_if<compiled::CharacterDefinition>(&archetype.configuration))
            append_character_roots(*character);
    const auto append_stage_cast = [&](Node& entry, const Stage& stage) {
        for (const auto& cast : stage.cast) {
            const auto character = std::ranges::find_if(characters, [&](const auto& candidate) {
                return candidate.identity.id == cast.character;
            });
            if (character == characters.end())
                continue;
            const auto profile = std::ranges::find(
                character->profiles, cast.profile_id.value_or(character->defaults.profile_id),
                &compiled::CharacterPresentationProfile::id);
            if (profile == character->profiles.end())
                continue;
            const auto edges = character_profile_edges(*character, *profile);
            entry.edges.insert(edges.begin(), edges.end());
            if (profile->model)
                character_humanoid_features(entry, *profile->model);
        }
    };

    const auto collect = [&](const auto& self, Node& entry, const std::vector<StageNode>& nodes,
                             std::size_t depth, const std::string& owner,
                             const std::string& owner_code) -> Result<void, Diagnostics> {
        if (nodes.empty())
            return Result<void, Diagnostics>::success();
        if (depth >= max_stage_node_depth)
            return graph_error<void>(owner_code, owner + ": Stage Node depth limit exceeded");
        std::set<StageNodeId> siblings;
        for (const auto& node : nodes) {
            if (!siblings.insert(node.id).second || ++entry.direct_nodes > max_expanded_stage_nodes)
                return graph_error<void>(owner_code,
                                         owner + ": duplicate or excessive Stage Nodes");
            if (node.bindings.empty()) {
                auto checked = validate_stage_node(node);
                if (!checked) {
                    for (auto& issue : checked.error())
                        issue.message = owner + ", node " + node.id.text() + ": " + issue.message;
                    return Result<void, Diagnostics>::failure(std::move(checked.error()));
                }
            }
            if (node.composition) {
                entry.edges.insert(*node.composition);
                ++entry.composition_counts[*node.composition];
            }
            for (const auto& [name, value] : node.inputs) {
                (void)name;
                append_composition_value(entry.edges, value);
            }
            collect_node(entry, node, node.transform, graph.m_animation_mask_images,
                         graph.m_text_icon_assets);
            // Declared external libraries are package dependencies, not
            // mounted readiness dependencies until an actual clip is played.
            for (const auto& attachment : node.attachments)
                if (const auto* model = std::get_if<Model>(&attachment);
                    model && model->playback_catalog)
                    for (const auto& asset : model->playback_catalog->external_clip_dependencies) {
                        const auto clips = model->playback_catalog->external_clips.find(asset);
                        if (clips == model->playback_catalog->external_clips.end())
                            return graph_error<void>("model.selection_invalid",
                                                     "Missing declared external clip catalog.");
                        entry.edges.insert(asset);
                        entry.requires_model_vrm = true;
                        entry.requires_model_ozz |= std::ranges::any_of(
                            clips->second, [](const auto& clip) { return !clip.channels.empty(); });
                    }
            auto children = self(self, entry, node.children, depth + 1, owner, owner_code);
            if (!children)
                return children;
        }
        return Result<void, Diagnostics>::success();
    };

    for (const auto& [id, stage] : definitions.stages) {
        declared.emplace_back(id);
        auto& entry = graph.m_nodes[id];
        entry.requires_spatial_3d = stage.space == StageSpace::World3D;
        append_stage_cast(entry, stage);
        for (const auto& output : stage.outputs)
            for (const auto& pass : output.postprocess) {
                entry.edges.insert(pass.material);
                for (const auto& texture : pass.textures)
                    entry.edges.insert(texture.source);
            }
        if (id != stage.id)
            return graph_error<FeatureContractGraph>("spatial.invalid_stage",
                                                     "Invalid Stage: " + id.text());
        auto collected =
            collect(collect, entry, stage.nodes, 0, "Stage " + id.text(), "spatial.invalid_stage");
        if (!collected)
            return Result<FeatureContractGraph, Diagnostics>::failure(std::move(collected.error()));
        const auto tracks = validate_inline_tracks(stage.motion_tracks, stage.nodes, stage.cast);
        if (!tracks)
            return Result<FeatureContractGraph, Diagnostics>::failure(tracks.error());
        for (const auto& track : stage.motion_tracks) {
            if (auto added = add_track_assets(entry, track); !added)
                return Result<FeatureContractGraph, Diagnostics>::failure(added.error());
            for (const auto& marker : track.markers)
                if (marker.composition_signal)
                    return graph_error<FeatureContractGraph>(
                        "composition.signal_owner", "Signal markers must have a Composition owner");
        }
    }
    std::size_t composition_index = 0;
    for (const auto& [id, composition] : definitions.compositions) {
        const auto path = "/compositions/" + std::to_string(composition_index++);
        auto contract = validate_composition_contract(composition.contract, path, assets);
        if (!contract)
            return Result<FeatureContractGraph, Diagnostics>::failure(std::move(contract.error()));
        declared.emplace_back(id);
        graph.m_composition_contracts.emplace(id, composition.contract);
        auto& entry = graph.m_nodes[id];
        for (const auto& [name, input] : composition.contract.inputs) {
            (void)name;
            append_composition_value(entry.edges, input.default_value);
            for (const auto& style : input.type.allowed_styles)
                entry.edges.insert(style);
        }
        for (const auto& [name, signal] : composition.contract.signals) {
            (void)name;
            for (const auto& [field, type] : signal) {
                (void)field;
                for (const auto& style : type.allowed_styles)
                    entry.edges.insert(style);
            }
        }
        if (id != composition.id)
            return graph_error<FeatureContractGraph>("spatial.invalid_composition",
                                                     "Invalid Composition: " + id.text());
        auto collected = collect(collect, entry, composition.nodes, 0, "Composition " + id.text(),
                                 "spatial.invalid_composition");
        if (!collected)
            return Result<FeatureContractGraph, Diagnostics>::failure(std::move(collected.error()));
        const auto tracks = validate_inline_tracks(composition.motion_tracks, composition.nodes);
        if (!tracks)
            return Result<FeatureContractGraph, Diagnostics>::failure(tracks.error());
        for (const auto& track : composition.motion_tracks)
            if (auto added = add_track_assets(entry, track); !added)
                return Result<FeatureContractGraph, Diagnostics>::failure(added.error());
        const auto defaults =
            resolve_composition_inputs(composition.contract, {}, {}, path + "/inputs", assets);
        if (!defaults)
            return Result<FeatureContractGraph, Diagnostics>::failure(defaults.error());
        for (std::size_t t = 0; t < composition.motion_tracks.size(); ++t)
            for (std::size_t m = 0; m < composition.motion_tracks[t].markers.size(); ++m) {
                const auto& marker = composition.motion_tracks[t].markers[m];
                if (marker.composition_signal) {
                    const auto signal = resolve_composition_signal(
                        composition.contract, defaults.value(), *marker.composition_signal,
                        path + "/motionTracks/" + std::to_string(t) + "/markers/" +
                            std::to_string(m) + "/signal",
                        assets);
                    if (!signal)
                        return Result<FeatureContractGraph, Diagnostics>::failure(signal.error());
                    append_signal_values(entry.edges, *marker.composition_signal);
                    append_signal_values(graph.m_composition_signal_roots[id],
                                         *marker.composition_signal);
                }
            }
    }
    for (const auto& [id, track] : definitions.motion_tracks) {
        if (id != track.id)
            return graph_error<FeatureContractGraph>("motion.invalid_track",
                                                     "Motion Track ID mismatch");
        const auto checked = validate_motion_track(track);
        if (!checked)
            return Result<FeatureContractGraph, Diagnostics>::failure(checked.error());
        auto& entry = graph.m_nodes[id];
        if (auto added = add_track_assets(entry, track); !added)
            return Result<FeatureContractGraph, Diagnostics>::failure(added.error());
        for (const auto& marker : track.markers)
            if (marker.composition_signal)
                append_signal_values(entry.edges, *marker.composition_signal);
    }
    std::set<StageMountSlotId> session_slots;
    for (const auto& mount : definitions.session_stages) {
        if (!session_slots.insert(mount.slot).second)
            return graph_error<FeatureContractGraph>(
                "spatial.duplicate_mount", "Duplicate Session Stage slot: " + mount.slot.text());
        const auto stage = definitions.stages.find(mount.stage);
        if (stage == definitions.stages.end() || !valid_dynamic_stage_target(stage->second))
            return graph_error<FeatureContractGraph>(
                "spatial.missing_stage", "Invalid Session mount Stage: " + mount.stage.text());
        if ((mount.bounds && !valid_stage_mount_bounds(*mount.bounds)) ||
            mount.during_modal_activity > StageDuringModalActivity::Visible)
            return graph_error<FeatureContractGraph>(
                "spatial.invalid_mount", "Invalid Session Stage mount: " + mount.slot.text());
    }
    std::vector<std::pair<std::string, const std::vector<RoomStageMount>*>> room_stacks;
    for (const auto& [room, mounts] : definitions.room_mounts)
        room_stacks.emplace_back(room.text(), &mounts);
    for (const auto& [archetype, configuration] : definitions.room_archetypes)
        room_stacks.emplace_back("archetype:" + archetype.text(), &configuration.mounts);
    for (const auto& [room, stack] : room_stacks) {
        const auto& mounts = *stack;
        std::set<StageMountSlotId> slots;
        std::set<StageId> continuous_stages;
        for (const auto& mount : mounts) {
            if (!slots.insert(mount.slot).second)
                return graph_error<FeatureContractGraph>(
                    "spatial.duplicate_mount", "Duplicate Stage mount slot in Room: " + room);
            const auto stage = definitions.stages.find(mount.stage);
            if (stage == definitions.stages.end())
                return graph_error<FeatureContractGraph>(
                    "spatial.missing_stage", "Unknown mounted Stage: " + mount.stage.text());
            if (stage->second.continuity == StageContinuity::Continuous &&
                !continuous_stages.insert(mount.stage).second)
                return graph_error<FeatureContractGraph>("spatial.duplicate_continuous_mount",
                                                         "Duplicate continuous Stage in Room: " +
                                                             room);
            if (mount.camera) {
                const auto count_cameras = [&](const auto& self,
                                               const std::vector<StageNode>& nodes) -> size_t {
                    size_t count = 0;
                    for (const auto& node : nodes) {
                        if (node.id == *mount.camera &&
                            std::ranges::any_of(node.attachments, [](const auto& attachment) {
                                return std::holds_alternative<Camera>(attachment);
                            }))
                            ++count;
                        count += self(self, node.children);
                    }
                    return count;
                };
                if (count_cameras(count_cameras, stage->second.nodes) != 1)
                    return graph_error<FeatureContractGraph>(
                        "spatial.invalid_mount_camera",
                        "Room mount Camera must identify a unique authored Camera in Stage: " +
                            mount.stage.text());
            }
        }
    }

    std::vector<std::pair<const std::vector<RoomStageMount>*, const std::vector<DropSurfaceClaim>*>>
        drop_stacks;
    for (const auto& [room, claims] : definitions.room_drop_surfaces) {
        const auto found = definitions.room_mounts.find(room);
        drop_stacks.emplace_back(found == definitions.room_mounts.end() ? nullptr : &found->second,
                                 &claims);
    }
    for (const auto& [archetype, configuration] : definitions.room_archetypes)
        drop_stacks.emplace_back(&configuration.mounts, &configuration.drop_surfaces);
    for (const auto& [mounts, drops] : drop_stacks) {
        std::set<std::pair<StageMountSlotId, StageNodeAddress>> seen;
        for (const auto& claim : *drops) {
            if (!mounts || !seen.emplace(claim.mount, claim.node).second)
                return graph_error<FeatureContractGraph>(
                    "spatial.invalid_drop_claim", "Missing mount or duplicate Drop Surface claim");
            const auto mount = std::ranges::find(*mounts, claim.mount, &RoomStageMount::slot);
            if (mount == mounts->end())
                return graph_error<FeatureContractGraph>(
                    "spatial.invalid_drop_claim", "Drop Surface claim references an unknown mount");
            const auto stage = definitions.stages.find(mount->stage);
            if (stage == definitions.stages.end())
                return graph_error<FeatureContractGraph>(
                    "spatial.invalid_drop_claim", "Drop Surface claim references an unknown Stage");
            const auto find_node = [&](const StageNodeAddress& address) -> const StageNode* {
                if (!valid_stage_node_address(address))
                    return nullptr;
                const auto* nodes = &stage->second.nodes;
                for (const auto& path : address.composition_instances) {
                    const auto* instance = local_target(*nodes, path);
                    if (!instance || !instance->composition)
                        return nullptr;
                    const auto composition = definitions.compositions.find(*instance->composition);
                    if (composition == definitions.compositions.end())
                        return nullptr;
                    nodes = &composition->second.nodes;
                }
                return local_target(*nodes, address.terminal);
            };
            const auto* node = find_node(claim.node);
            if (!node)
                return graph_error<FeatureContractGraph>(
                    "spatial.invalid_drop_claim", "Drop Surface claim references an unknown node");
            const auto attachment = std::ranges::find_if(node->attachments, [](const auto& value) {
                return std::holds_alternative<DropSurface>(value);
            });
            if (attachment == node->attachments.end() ||
                !valid_drop_surface(std::get<DropSurface>(*attachment), stage->second.space))
                return graph_error<FeatureContractGraph>(
                    "spatial.invalid_drop_claim", "Claimed node has no compatible Drop Surface");
            if (const auto* pool =
                    std::get_if<WorldDropSlots>(&std::get<DropSurface>(*attachment).geometry))
                for (const auto& slot : pool->slots)
                    if (!find_node(slot.anchor))
                        return graph_error<FeatureContractGraph>("spatial.invalid_drop_slot",
                                                                 "Drop Slot anchor is unresolved");
        }
    }

    // Validate every declared Composition, not just those currently mounted. Memoized expansion
    // sizes account for repeated instances without allocating the expanded tree.
    struct Expansion {
        std::size_t depth;
        std::size_t count;
    };
    std::map<FeatureDependency, Expansion> expansions;
    std::set<FeatureDependency> active;
    const auto expansion = [&](const auto& self, const FeatureDependency& key,
                               std::size_t stack_depth) -> Result<Expansion, Diagnostics> {
        if (stack_depth > max_composition_depth)
            return graph_error<Expansion>("spatial.composition_depth",
                                          "Composition nesting exceeds its limit");
        if (active.contains(key))
            return graph_error<Expansion>("spatial.composition_cycle",
                                          "Composition cycle: " + dependency_text(key));
        if (const auto cached = expansions.find(key); cached != expansions.end())
            return Result<Expansion, Diagnostics>::success(cached->second);
        const auto node = graph.m_nodes.find(key);
        if (node == graph.m_nodes.end())
            return graph_error<Expansion>("spatial.missing_composition",
                                          "Unknown Composition: " + dependency_text(key));
        active.insert(key);
        Expansion value{0, node->second.direct_nodes};
        for (const auto& [child, occurrences] : node->second.composition_counts) {
            const auto nested = self(self, FeatureDependency{child}, stack_depth + 1);
            if (!nested)
                return nested;
            value.depth = std::max(value.depth, nested.value().depth + 1);
            if (value.depth > max_composition_depth)
                return graph_error<Expansion>("spatial.composition_depth",
                                              "Composition nesting exceeds its limit");
            if (nested.value().count > (max_expanded_stage_nodes - value.count) / occurrences)
                return graph_error<Expansion>(
                    "spatial.node_limit", "Expanded Stage or Composition exceeds its node limit");
            value.count += nested.value().count * occurrences;
        }
        active.erase(key);
        expansions.emplace(key, value);
        return Result<Expansion, Diagnostics>::success(value);
    };
    for (const auto& key : declared) {
        const auto checked = expansion(expansion, key, 0);
        if (!checked)
            return Result<FeatureContractGraph, Diagnostics>::failure(checked.error());
    }

    declared.insert(declared.end(), extra_motion_roots.begin(), extra_motion_roots.end());
    for (std::size_t i = 0; i < extra_composition_roots.size(); ++i) {
        const auto& root = extra_composition_roots[i];
        const auto path = "/compositionOverrideRoots/" + std::to_string(i);
        const auto composition = definitions.compositions.find(root.composition);
        if (composition == definitions.compositions.end())
            return graph_error<FeatureContractGraph>("composition.unknown_override_root",
                                                     "Unknown Composition override root",
                                                     path + "/composition");
        const auto input = composition->second.contract.inputs.find(root.input);
        if (input == composition->second.contract.inputs.end())
            return graph_error<FeatureContractGraph>("composition.unknown_override_input",
                                                     "Unknown Composition override input",
                                                     path + "/input");
        auto checked =
            validate_composition_value(input->second.type, root.value, path + "/value", assets);
        if (!checked)
            return Result<FeatureContractGraph, Diagnostics>::failure(std::move(checked.error()));
        auto effective = validate_composition_definition(definitions, composition->second, assets,
                                                         {{root.input, root.value}});
        if (!effective)
            return Result<FeatureContractGraph, Diagnostics>::failure(std::move(effective.error()));
        append_composition_value(graph.m_nodes[root.composition].edges, root.value);
    }

    for (const auto& [id, composition] : definitions.compositions) {
        (void)id;
        auto checked = validate_composition_definition(definitions, composition, assets);
        if (!checked)
            return Result<FeatureContractGraph, Diagnostics>::failure(std::move(checked.error()));
    }
    // A dynamic Composition dependency can be used by spawn_composition.
    // Disallow controllers anywhere in that expanded target, even if a
    // nested reusable Composition is shared with an ordinary Stage.
    std::map<CompositionId, bool> controller_compositions;
    const auto contains_controller = [&](const auto& self, const std::vector<StageNode>& nodes,
                                         std::size_t depth) -> bool {
        if (nodes.empty())
            return false;
        if (depth >= max_stage_node_depth)
            return true;
        for (const auto& node : nodes) {
            if (std::ranges::any_of(node.attachments,
                                    [](const auto& attachment) {
                                        return std::holds_alternative<StageControllerAttachment>(
                                            attachment);
                                    }) ||
                self(self, node.children, depth + 1))
                return true;
            if (node.composition) {
                if (const auto found = controller_compositions.find(*node.composition);
                    found != controller_compositions.end()) {
                    if (found->second)
                        return true;
                } else {
                    const auto composition = definitions.compositions.find(*node.composition);
                    if (composition == definitions.compositions.end())
                        return true;
                    const bool result = self(self, composition->second.nodes, depth + 1);
                    controller_compositions.emplace(*node.composition, result);
                    if (result)
                        return true;
                }
            }
        }
        return false;
    };
    const auto check_spawn_targets =
        [&](const auto& self, const std::vector<StageNode>& nodes) -> Result<void, Diagnostics> {
        for (const auto& node : nodes) {
            for (const auto& attachment : node.attachments) {
                const auto* controller = std::get_if<StageControllerAttachment>(&attachment);
                if (!controller)
                    continue;
                auto compositions = controller->dependencies.compositions;
                compositions.insert(controller->inferred_dependencies.compositions.begin(),
                                    controller->inferred_dependencies.compositions.end());
                for (const auto& id : compositions) {
                    const auto target = definitions.compositions.find(id);
                    if (target == definitions.compositions.end())
                        return graph_error<void>("spatial.missing_dependency",
                                                 "Unknown Controller Composition: " + id.text());
                    if (contains_controller(contains_controller, target->second.nodes, 0))
                        return graph_error<void>("stage.controller_spawn_recursion",
                                                 "Controller spawn target contains a Controller: " +
                                                     id.text());
                }
            }
            auto children = self(self, node.children);
            if (!children)
                return children;
        }
        return Result<void, Diagnostics>::success();
    };
    for (const auto& [id, stage] : definitions.stages) {
        if (auto motion = validate_stage_ambient_motion(definitions, stage); !motion)
            return Result<FeatureContractGraph, Diagnostics>::failure(motion.error());
        auto checked = check_spawn_targets(check_spawn_targets, stage.nodes);
        if (!checked)
            return Result<FeatureContractGraph, Diagnostics>::failure(checked.error());
    }
    for (const auto& [id, composition] : definitions.compositions) {
        auto checked = check_spawn_targets(check_spawn_targets, composition.nodes);
        if (!checked)
            return Result<FeatureContractGraph, Diagnostics>::failure(checked.error());
    }
    // Activity Stages and typed literal inputs are package roots even when no
    // Room or Session mount refers to them. Actual evaluated inputs are
    // admitted at the mounted candidate boundary, below.
    for (const auto& scene : scenes)
        for (const auto& instruction : scene.program.instructions)
            if (const auto* activity =
                    std::get_if<compiled::RunStageActivityInstruction>(&instruction)) {
                declared.emplace_back(activity->stage);
                std::set<FeatureDependency> operands;
                for (const auto& [name, source] : activity->inputs) {
                    (void)name;
                    if (const auto* literal = std::get_if<CompositionValue>(&source))
                        append_composition_value(operands, *literal);
                }
                declared.insert(declared.end(), operands.begin(), operands.end());
            }
    graph.m_package_roots = declared;
    declared.insert(declared.end(), extra_resource_roots.begin(), extra_resource_roots.end());
    graph.m_declared_roots = declared;
    auto closure = graph.closure(declared);
    if (!closure)
        return Result<FeatureContractGraph, Diagnostics>::failure(closure.error());
    graph.m_declared = std::move(closure.value());

    // Declared resource closure is conservative; mounted candidates must not
    // acquire overridden defaults or operands from unrelated Scene cues.
    std::set<StageId> sibling_consumers;
    for (const auto& [id, stage] : definitions.stages) {
        Node effective;
        effective.requires_spatial_3d = stage.space == StageSpace::World3D;
        append_stage_cast(effective, stage);
        for (const auto& output : stage.outputs)
            for (const auto& pass : output.postprocess) {
                effective.edges.insert(pass.material);
                for (const auto& texture : pass.textures)
                    effective.edges.insert(texture.source);
            }
        FeatureClosure identities;
        identities.reachable.insert(id);
        const auto checked = visit_effective_stage_nodes(
            definitions, stage,
            [&](const StageNode& node, const CompositionInputs& mounted) {
                collect_node(effective, node, node.transform, graph.m_animation_mask_images,
                             graph.m_text_icon_assets);
                if (std::ranges::any_of(stage_surface_uses(node.attachments), [](const auto& use) {
                        return use.source->mount.has_value();
                    }))
                    sibling_consumers.insert(id);
                if (node.composition && identities.reachable.insert(*node.composition).second) {
                    const auto owner = definitions.compositions.find(*node.composition);
                    if (owner != definitions.compositions.end())
                        for (const auto& track : owner->second.motion_tracks)
                            for (const auto& marker : track.markers)
                                if (marker.composition_signal)
                                    append_signal_values(effective.edges,
                                                         *marker.composition_signal);
                }
                for (const auto& [name, value] : mounted) {
                    (void)name;
                    append_composition_value(effective.edges, value);
                }
            },
            assets);
        if (!checked)
            return Result<FeatureContractGraph, Diagnostics>::failure(checked.error());
        std::vector<FeatureDependency> roots(effective.edges.begin(), effective.edges.end());
        roots.insert(roots.end(), effective.message_icon_edges.begin(),
                     effective.message_icon_edges.end());
        auto candidate = graph.closure(roots);
        if (!candidate)
            return Result<FeatureContractGraph, Diagnostics>::failure(candidate.error());
        merge_closure(candidate.value(), identities);
        candidate.value().explicit_region_masks.insert(effective.explicit_region_masks.begin(),
                                                       effective.explicit_region_masks.end());
        candidate.value().region_highlight_masks.insert(effective.region_highlight_masks.begin(),
                                                        effective.region_highlight_masks.end());
        if (effective.requires_spatial_3d)
            candidate.value().required_features.emplace(spatial_3d_feature);
        if (effective.requires_model_3d)
            candidate.value().required_features.emplace(model_3d_feature);
        if (effective.requires_model_ozz)
            candidate.value().required_features.emplace(model_ozz_feature);
        if (effective.requires_model_vrm) {
            candidate.value().required_features.emplace(model_vrm_feature);
            candidate.value().required_features.emplace(model_3d_feature);
            candidate.value().required_features.emplace(spatial_3d_feature);
        }
        graph.m_shadow_caster_materials.insert(effective.shadow_caster_materials.begin(),
                                               effective.shadow_caster_materials.end());
        graph.m_effective_stages.emplace(id, std::move(candidate.value()));
    }
    // Rooms, Archetypes and the Session each declare a complete set of sibling mounts. Scene and
    // Lua mounts are checked when they are published.
    const auto validate_siblings =
        [&](const std::string& context, const auto& declarations,
            const PresentationOwner& owner) -> Result<void, Diagnostics> {
        if (std::ranges::none_of(declarations, [&](const auto& mount) {
                return sibling_consumers.contains(mount.stage);
            }))
            return Result<void, Diagnostics>::success();
        std::vector<StageMount> mounts;
        for (const auto& mount : declarations)
            mounts.push_back({{owner, mount.slot}, mount.stage});
        auto prepared = StageOccurrences{}.prepare(definitions, mounts);
        auto errors = prepared ? missing_surface_diagnostics(prepared.value().snapshot())
                               : std::move(prepared).error();
        for (auto& error : errors)
            error.message = context + ": " + error.message;
        return errors.empty() ? Result<void, Diagnostics>::success()
                              : Result<void, Diagnostics>::failure(std::move(errors));
    };
    const PresentationOwner context_owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    for (const auto& [room, mounts] : definitions.room_mounts)
        if (auto valid = validate_siblings("Room " + room.text(), mounts, context_owner); !valid)
            return Result<FeatureContractGraph, Diagnostics>::failure(std::move(valid).error());
    for (const auto& [archetype, configuration] : definitions.room_archetypes)
        if (auto valid = validate_siblings("Room Archetype " + archetype.text(),
                                           configuration.mounts, context_owner);
            !valid)
            return Result<FeatureContractGraph, Diagnostics>::failure(std::move(valid).error());
    if (auto valid = validate_siblings("Session", definitions.session_stages, context_owner);
        !valid)
        return Result<FeatureContractGraph, Diagnostics>::failure(std::move(valid).error());
    for (const auto& [key, node] : graph.m_nodes) {
        (void)key;
        graph.m_shadow_caster_materials.insert(node.shadow_caster_materials.begin(),
                                               node.shadow_caster_materials.end());
    }
    return Result<FeatureContractGraph, Diagnostics>::success(std::move(graph));
}

Diagnostics FeatureContractGraph::shadow_caster_diagnostics(
    const std::set<MaterialId>& custom_vertex_materials) const
{
    Diagnostics result;
    for (const auto& material : m_shadow_caster_materials)
        if (custom_vertex_materials.contains(material))
            result.push_back(
                {.code = "stage.shadow_custom_vertex",
                 .message = "Material '" + material.text() +
                            "' uses a custom vertex shader and cannot cast shadows.",
                 .severity = ErrorSeverity::Warning,
                 .json_pointer = "/materials/" + material.text() + "/data/shader/vertex"});
    return result;
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::closure(std::span<const FeatureDependency> roots,
                              bool include_message_icons) const
{
    FeatureClosure result;
    std::vector<FeatureDependency> pending(roots.begin(), roots.end());
    while (!pending.empty()) {
        auto key = std::move(pending.back());
        pending.pop_back();
        if (!result.reachable.insert(key).second)
            continue;
        const auto found = m_nodes.find(key);
        if (found == m_nodes.end())
            return graph_error<FeatureClosure>("spatial.missing_dependency",
                                               "Unknown Feature Contract dependency: " +
                                                   dependency_text(key));
        if (const auto r = resource(key))
            result.resources.insert(*r);
        if (found->second.requires_spatial_3d)
            result.required_features.emplace(spatial_3d_feature);
        if (found->second.requires_model_3d)
            result.required_features.emplace(model_3d_feature);
        if (found->second.requires_model_ozz)
            result.required_features.emplace(model_ozz_feature);
        if (found->second.requires_model_vrm) {
            result.required_features.emplace(model_vrm_feature);
            result.required_features.emplace(model_3d_feature);
            result.required_features.emplace(spatial_3d_feature);
        }
        result.explicit_region_masks.insert(found->second.explicit_region_masks.begin(),
                                            found->second.explicit_region_masks.end());
        result.region_highlight_masks.insert(found->second.region_highlight_masks.begin(),
                                             found->second.region_highlight_masks.end());
        pending.insert(pending.end(), found->second.edges.begin(), found->second.edges.end());
        if (include_message_icons)
            pending.insert(pending.end(), found->second.message_icon_edges.begin(),
                           found->second.message_icon_edges.end());
    }
    return Result<FeatureClosure, Diagnostics>::success(std::move(result));
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::projected_package_inclusion(std::span<const FeatureDependency> retained_roots,
                                                  bool include_message_icons) const
{
    auto roots = m_package_roots;
    roots.insert(roots.end(), retained_roots.begin(), retained_roots.end());
    return closure(roots, include_message_icons);
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::package_inclusion_without_message_icons() const
{
    return closure(m_declared_roots, false);
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::mandatory_readiness(std::span<const StageMount> mounted) const
{
    std::vector<FeatureDependency> roots;
    append_mounts(roots, mounted);
    return effective_closure(roots);
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::speculative_prefetch(std::span<const StageId> predicted) const
{
    const std::vector<FeatureDependency> roots(predicted.begin(), predicted.end());
    return closure(roots);
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::runtime_demand(std::span<const FeatureDependency> demanded) const
{
    return effective_closure(demanded);
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::residency(std::span<const StageMount> current,
                                std::span<const StageMount> candidate,
                                std::span<const StageMount> predecessor) const
{
    std::vector<FeatureDependency> roots;
    append_mounts(roots, current);
    append_mounts(roots, candidate);
    append_mounts(roots, predecessor);
    return effective_closure(roots);
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::effective_closure(std::span<const FeatureDependency> roots) const
{
    FeatureClosure result;
    for (const auto& root : roots) {
        if (!m_declared.reachable.contains(root))
            return graph_error<FeatureClosure>(
                "spatial.unadmitted_dependency",
                "Dependency is outside the declared Feature Contract: " + dependency_text(root));
        if (const auto* stage = std::get_if<StageId>(&root)) {
            const auto found = m_effective_stages.find(*stage);
            if (found == m_effective_stages.end())
                return graph_error<FeatureClosure>("spatial.missing_dependency",
                                                   "Unknown Stage: " + stage->text());
            merge_closure(result, found->second);
        } else {
            const auto found = closure(std::span(&root, 1));
            if (!found)
                return found;
            merge_closure(result, found.value());
        }
    }
    return Result<FeatureClosure, Diagnostics>::success(std::move(result));
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::mounted_readiness(const StageSnapshot& snapshot) const
{
    Node effective;
    if (snapshot.activity)
        for (const auto& [name, value] : snapshot.activity->inputs) {
            (void)name;
            append_composition_value(effective.edges, value);
        }
    FeatureClosure identities;
    for (const auto& output : snapshot.outputs) {
        const auto* viewport = std::get_if<ViewportOutput>(&output.target);
        if (viewport && !viewport->visible)
            continue;
        for (const auto& pass : output.postprocess) {
            effective.edges.insert(pass.material);
            for (const auto& texture : pass.textures)
                effective.edges.insert(texture.source);
        }
    }
    for (const auto& stage : snapshot.stages) {
        for (const auto& [occurrence, libraries] : mounted_motion_clip_assets(snapshot, stage)) {
            effective.edges.insert(libraries.begin(), libraries.end());
            effective.requires_model_vrm = effective.requires_model_ozz = true;
        }
        // Legacy Room lowering is not an authored Stage root.
        if (!m_effective_stages.contains(stage.stage)) {
            // Only the additive region attachments participate in this
            // graph; do not admit unrelated legacy visual dependencies.
            for (const auto& node : stage.nodes) {
                StageNode region_node{
                    .id = StageNodeId::create("mounted-interactable-regions").value()};
                for (const auto& attachment : node.attachments)
                    if (const auto* region = std::get_if<InputRegion>(&attachment);
                        region && !region->legacy_owner_order && region->admits_input) {
                        region_node.attachments.emplace_back(*region);
                    }
                if (std::ranges::any_of(region_node.attachments, [](const auto& item) {
                        const auto& region = std::get<InputRegion>(item);
                        return region.has_highlight() && region.sample_visual_alpha;
                    }))
                    for (const auto& attachment : node.attachments)
                        if (input_region_highlight_source(attachment))
                            region_node.attachments.push_back(attachment);
                collect_node(effective, region_node, Transform{}, m_animation_mask_images,
                             m_text_icon_assets);
            }
            continue;
        }
        identities.reachable.insert(stage.stage);
        effective.requires_spatial_3d |= stage.space == StageSpace::World3D;
        for (const auto& node : stage.nodes) {
            collect_node(effective, node, node.authored_transform, m_animation_mask_images,
                         m_text_icon_assets);
            if (const auto playback = snapshot.model_playback.find(node.key);
                playback != snapshot.model_playback.end()) {
                const auto collect_clip = [&](const ModelClipEntry& entry) {
                    if (entry.request.clip_asset) {
                        effective.edges.insert(*entry.request.clip_asset);
                        effective.requires_model_vrm = true;
                        effective.requires_model_ozz |= !entry.definition.channels.empty();
                    }
                };
                for (const auto& [id, entry] : playback->second.entries())
                    collect_clip(entry);
                for (const auto& [id, fade] : playback->second.crossfades())
                    for (const auto& entry : fade.outgoing)
                        collect_clip(entry);
            }
            if (const auto desired = snapshot.desired_motion.find(node.key);
                desired != snapshot.desired_motion.end()) {
                for (const auto& [id, value] : desired->second)
                    if (const auto* binding = std::get_if<BoundStageNodeMotion>(&value);
                        binding && binding->enabled &&
                        binding->track.kind == MotionTrackRefKind::Record)
                        effective.edges.insert(binding->track.id);
            }
            if (node.composition) {
                identities.reachable.insert(*node.composition);
                const auto contract = m_composition_contracts.find(*node.composition);
                if (contract == m_composition_contracts.end() ||
                    node.composition_inputs.size() != contract->second.inputs.size())
                    return graph_error<FeatureClosure>(
                        "composition.invalid_mounted_inputs",
                        "Mounted Composition must supply its complete resolved input contract");
                for (const auto& [name, value] : node.composition_inputs) {
                    const auto input = contract->second.inputs.find(name);
                    if (input == contract->second.inputs.end())
                        return graph_error<FeatureClosure>("composition.invalid_mounted_inputs",
                                                           "Unknown mounted Composition input: " +
                                                               name);
                    auto checked = validate_composition_value(
                        input->second.type, value, composition_pointer_child("/inputs", name),
                        m_asset_kinds ? &*m_asset_kinds : nullptr);
                    if (!checked)
                        return Result<FeatureClosure, Diagnostics>::failure(
                            std::move(checked.error()));
                }
                if (const auto found = m_composition_signal_roots.find(*node.composition);
                    found != m_composition_signal_roots.end())
                    effective.edges.insert(found->second.begin(), found->second.end());
            } else if (!node.composition_inputs.empty()) {
                return graph_error<FeatureClosure>(
                    "composition.invalid_mounted_inputs",
                    "Resolved Composition inputs require a mounted Composition");
            }
            for (const auto& [name, value] : node.composition_inputs) {
                (void)name;
                append_composition_value(effective.edges, value);
            }
        }
    }
    for (const auto& identity : identities.reachable)
        if (!m_declared.reachable.contains(identity))
            return graph_error<FeatureClosure>("spatial.unadmitted_dependency",
                                               "Unknown mounted contract: " +
                                                   dependency_text(identity));
    std::vector<FeatureDependency> roots(effective.edges.begin(), effective.edges.end());
    roots.insert(roots.end(), effective.message_icon_edges.begin(),
                 effective.message_icon_edges.end());
    auto result = effective_closure(roots);
    if (!result)
        return result;
    merge_closure(result.value(), identities);
    result.value().explicit_region_masks.insert(effective.explicit_region_masks.begin(),
                                                effective.explicit_region_masks.end());
    result.value().region_highlight_masks.insert(effective.region_highlight_masks.begin(),
                                                 effective.region_highlight_masks.end());
    if (effective.requires_spatial_3d)
        result.value().required_features.emplace(spatial_3d_feature);
    if (effective.requires_model_3d)
        result.value().required_features.emplace(model_3d_feature);
    if (effective.requires_model_ozz)
        result.value().required_features.emplace(model_ozz_feature);
    if (effective.requires_model_vrm) {
        result.value().required_features.emplace(model_vrm_feature);
        result.value().required_features.emplace(model_3d_feature);
        result.value().required_features.emplace(spatial_3d_feature);
    }
    if (!std::ranges::includes(m_declared.required_features, result.value().required_features))
        return graph_error<FeatureClosure>("spatial.unadmitted_feature",
                                           "Mounted candidate requires an undeclared feature");
    return result;
}

Result<StageControllerAllowlist, Diagnostics>
FeatureContractGraph::controller_allowlist(const StageSnapshot& snapshot,
                                           StageOccurrenceId owner) const
{
    for (const auto& stage : snapshot.stages) {
        const auto node = std::ranges::find(stage.nodes, owner, &MountedStageNode::occurrence);
        if (node == stage.nodes.end())
            continue;
        const auto attachment = std::ranges::find_if(node->attachments, [](const auto& item) {
            return std::holds_alternative<StageControllerAttachment>(item);
        });
        if (attachment == node->attachments.end())
            break;
        StageControllerAllowlist result;
        const auto& controller = std::get<StageControllerAttachment>(*attachment);
        append_controller_dependencies(result.admitted, controller);
        // Resolved inputs of the containing instance belong to this
        // occurrence, not to all instances of its Composition definition.
        if (!node->key.address.composition_instances.empty()) {
            auto key = node->key;
            key.address.terminal = std::move(key.address.composition_instances.back());
            key.address.composition_instances.pop_back();
            const auto* mount = mounted_stage_node(snapshot, key);
            if (!mount || !mount->composition)
                return graph_error<StageControllerAllowlist>("stage.invalid_controller_owner",
                                                             "Missing Controller instance");
            for (const auto& [name, value] : mount->composition_inputs)
                append_composition_value(result.admitted, value);
        }
        const std::vector<FeatureDependency> roots(result.admitted.begin(), result.admitted.end());
        auto ready = effective_closure(roots);
        if (!ready)
            return Result<StageControllerAllowlist, Diagnostics>::failure(std::move(ready.error()));
        result.readiness = std::move(ready.value());
        if (controller.requires_spatial_3d)
            result.readiness.required_features.emplace(spatial_3d_feature);
        return Result<StageControllerAllowlist, Diagnostics>::success(std::move(result));
    }
    return graph_error<StageControllerAllowlist>("stage.invalid_controller_owner",
                                                 "Unknown live Controller occurrence");
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::mounted_residency(const StageSnapshot* candidate,
                                        const StageSnapshot* predecessor) const
{
    FeatureClosure result;
    for (const auto* snapshot : {candidate, predecessor}) {
        if (!snapshot)
            continue;
        auto closure = mounted_readiness(*snapshot);
        if (!closure)
            return closure;
        merge_closure(result, closure.value());
    }
    return Result<FeatureClosure, Diagnostics>::success(std::move(result));
}

std::set<std::string> FeatureContractGraph::missing_compiled_features(
    const std::set<std::string>& compiled_features) const
{
    std::set<std::string> missing;
    std::set_difference(m_declared.required_features.begin(), m_declared.required_features.end(),
                        compiled_features.begin(), compiled_features.end(),
                        std::inserter(missing, missing.end()));
    return missing;
}

} // namespace noveltea::core
