#include "stage_realizers.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/material_parameter_value.hpp"

namespace noveltea::stage_detail {

core::Result<void, core::Diagnostics>
collect_world_sprites(const core::WorldStageOutputFrame& world,
                      std::vector<std::pair<StageSpriteKey, core::Visual>>& visuals,
                      std::set<StageSpriteKey>& panel_material_keys, SurfacePasses& panels,
                      SurfacePasses& materials, Rect viewport,
                      core::PresentationSnapshotRevision revision, const SurfaceAllocator& surfaces)
{
    using Result = core::Result<void, core::Diagnostics>;
    for (const auto& draw : world.draws) {
        if (std::holds_alternative<core::WorldModelPrimitive>(draw.attachment) ||
            std::holds_alternative<core::StageText>(draw.attachment))
            continue;
        const StageSpriteKey key{draw.node, draw.attachment_index};
        auto panel = prepare_layout_surface(panels, materials, draw, viewport, revision, surfaces);
        if (!panel)
            return Result::failure(std::move(panel).error());
        if (const auto* visual = std::get_if<core::Visual>(&draw.attachment)) {
            visuals.emplace_back(key, *visual);
        } else {
            const auto& mesh = std::get<core::Mesh>(draw.attachment);
            if (draw.layout_surface && mesh.material)
                return failure<void>(
                    "stage.layout_surface_material_conflict",
                    "A LayoutSurface panel cannot also use an Engine3D Mesh Material");
            if (draw.layout_surface && draw.layout_surface->material) {
                panel_material_keys.insert(key);
            }
            visuals.emplace_back(
                key,
                core::Visual{
                    .source =
                        mesh.texture
                            ? std::optional<core::compiled::Visual>{core::compiled::ImageVisual{
                                  *mesh.texture}}
                            : std::nullopt,
                    .material = draw.layout_surface && draw.layout_surface->material
                                    ? draw.layout_surface->material
                                    : mesh.material,
                    .transparent = mesh.transparent,
                    .color = std::nullopt,
                    .material_clocks = mesh.material_clocks});
        }
    }
    return Result::success();
}

core::Result<void, core::Diagnostics> prepare_world(RealizedStageOutput& realized,
                                                    core::WorldStageOutputFrame geometry,
                                                    const core::StageOutputSnapshot& output,
                                                    const SurfaceAllocator& depth_surfaces)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!depth_surfaces)
        return failure<void>("stage.surface_allocator_unavailable",
                             "World Camera output requires a depth surface allocator");
    auto surface = depth_surfaces(geometry.viewport);
    if (!surface)
        return Result::failure(std::move(surface).error());
    if (!surface.value())
        return failure<void>("stage.surface_allocator_invalid",
                             "World Camera output allocator returned an empty lease");
    if (const auto* id = std::get_if<core::RenderSurfaceId>(&output.target)) {
        realized.surface_id = *id;
        realized.surface = surface.value();
    }
    StageSurfacePass pass{
        std::move(surface).value(), geometry.viewport,
        WorldMeshBatch{geometry.matrices, {}, geometry.lighting, geometry.tone_mapping}};
    realized.world.emplace(output, std::move(geometry), std::move(pass));
    return Result::success();
}
void rebuild_world(RealizedStageOutput& output, const Sprites& sprites, const StageTexts& texts,
                   const decltype(RealizedStageFrame::models)& models, const SurfacePasses& panels,
                   SurfacePasses& materials, const Clock& clock,
                   const StageMotionNodeSamples* motion, core::StageMaterialReadback* readback)
{
    auto& world = *output.world;
    auto& batch = std::get<WorldMeshBatch>(world.pass.content);
    batch.lighting = world.geometry.lighting;
    batch.tone_mapping = world.geometry.tone_mapping;
    auto& commands = batch.commands;
    commands.clear();
    for (const auto& draw : world.geometry.draws) {
        if (const auto* part = std::get_if<core::WorldModelPrimitive>(&draw.attachment)) {
            const auto found = models.find(draw.node);
            if (found == models.end())
                continue;
            const auto& resource = found->second;
            const auto& asset = resource.geometry.asset();
            const auto& buffers = asset.buffers[part->mesh][part->primitive];
            const auto index = asset.model.meshes[part->mesh].primitives[part->primitive].material;
            static const core::PreparedModelMaterial fallback{};
            const auto& material = index ? asset.model.materials[*index] : fallback;
            const auto override =
                index ? resource.overrides.find(*index) : resource.overrides.end();
            const auto custom = index ? resource.materials.find(*index) : resource.materials.end();
            const auto& factor = material.base_color;
            WorldMeshCommand command{.shape = draw.shape,
                                     .world = draw.world,
                                     .color = {factor[0], factor[1], factor[2], factor[3]},
                                     .transparent = draw.transparent,
                                     .surface_source = std::nullopt};
            command.shadows = draw.shadows;
            core::PreparedModelTextureSlot slot{};
            for (const auto channel : core::model_texture_channels)
                if (const auto& texture = material.texture(channel)) {
                    slot = *texture;
                    break;
                }
            command.model =
                ModelDrawBuffers{buffers.vertices,
                                 buffers.indices,
                                 material.alpha_mode,
                                 material.alpha_cutoff,
                                 material.double_sided,
                                 {slot.offset[0], slot.offset[1], slot.scale[0], slot.scale[1]},
                                 slot.rotation,
                                 part->morph_weights};
            command.model->revision = batch.shadow_revision ? batch.shadow_revision->number() : 0;
            command.model->occurrence = draw.node.number();
            command.model->node = part->node;
            command.model->skin = part->skin;
            command.model->skin_matrices = part->skin_matrices;
            const auto& primitive = asset.model.meshes[part->mesh].primitives[part->primitive];
            if (!primitive.morph_deltas.empty()) {
                auto pin =
                    std::make_shared<assets::AssetLease<assets::ModelAsset>>(resource.geometry);
                command.model->morph_source =
                    std::shared_ptr<const core::PreparedModelPrimitive>(std::move(pin), &primitive);
            }
            if (index) {
                const auto texture = resource.textures.find(*index);
                if (texture != resource.textures.end())
                    command.texture = Texture{texture->second.asset().handle};
                else if (material.base_color_texture)
                    continue;
            }
            if (override != resource.overrides.end()) {
                command.model->alpha_mode =
                    override->second.alpha_mode.value_or(material.alpha_mode);
                command.model->alpha_cutoff =
                    override->second.alpha_cutoff.value_or(material.alpha_cutoff);
                command.model->double_sided =
                    override->second.double_sided.value_or(material.double_sided);
            }
            if (!material.unlit || custom != resource.materials.end()) {
                ModelPbrDraw pbr;
                pbr.factors = {material.metallic_factor, material.roughness_factor,
                               material.normal_scale, material.occlusion_strength};
                pbr.emissive = material.emissive_factor;
                if (index) {
                    for (const auto channel : core::model_texture_channels) {
                        const auto texture = resource.textures.find({*index, channel});
                        if (texture != resource.textures.end())
                            pbr.textures[static_cast<std::size_t>(channel)] =
                                Texture{texture->second.asset().handle};
                        pbr.linked[static_cast<std::size_t>(channel)] =
                            resource.linked_textures.contains({*index, channel});
                    }
                }
                command.model->pbr = std::move(pbr);
            }
            if (custom != resource.materials.end()) {
                auto& binding = command.material_binding.emplace();
                const auto& app = custom->second.application;
                binding.material = MaterialId(app.material.text());
                binding.material_texture_overrides = custom->second.texture_bindings;
                for (const auto& parameter : app.parameters) {
                    std::optional<ShaderUniformValue> value;
                    if (const auto* literal =
                            std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                                &parameter.source))
                        value = render_material_parameter_value(literal->value);
                    else if (const auto* standard = std::get_if<
                                 core::compiled::MaterialApplicationStandardFacetSource>(
                                 &parameter.source)) {
                        using Facet = core::compiled::MaterialApplicationStandardFacet;
                        float scalar = 0;
                        switch (standard->facet) {
                        case Facet::OccurrenceTime:
                            if (clock && custom->second.started_at)
                                scalar =
                                    std::chrono::duration<float>(
                                        std::max(std::chrono::microseconds{0},
                                                 clock->gameplay_time - *custom->second.started_at))
                                        .count();
                            break;
                        case Facet::PaintWidth:
                            scalar = part->bounds.max[0] - part->bounds.min[0];
                            break;
                        case Facet::PaintHeight:
                            scalar = part->bounds.max[1] - part->bounds.min[1];
                            break;
                        case Facet::ViewportWidth:
                            scalar = world.geometry.viewport.width;
                            break;
                        case Facet::ViewportHeight:
                            scalar = world.geometry.viewport.height;
                            break;
                        case Facet::CameraZoom:
                            scalar = 1;
                            break;
                        }
                        value = ShaderUniformValue{scalar};
                    }
                    if (value)
                        binding.material_uniform_overrides.push_back({parameter.name, *value});
                }
            }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
            command.editor_occurrence = draw.node;
            command.editor_model_node = part->node;
#endif
            commands.push_back(std::move(command));
            continue;
        }
        if (const auto* text = std::get_if<core::StageText>(&draw.attachment)) {
            const auto found = texts.find({draw.node, draw.attachment_index});
            if (found == texts.end())
                continue;
            auto logical_to_world = core::identity_matrix;
            logical_to_world[0] = static_cast<float>(1 / text->pixels_per_meter);
            logical_to_world[5] = -logical_to_world[0];
            WorldMeshCommand command{
                .shape = draw.shape,
                .world = draw.world,
                .transparent = true,
                .surface_source = std::nullopt,
                .text = stage_text_paint(*text, found->second, draw.node,
                                         core::multiply(draw.world, logical_to_world), clock,
                                         motion, true)};
            command.text->culled = draw.text_culled;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
            command.editor_occurrence = draw.node;
#endif
            commands.push_back(std::move(command));
            continue;
        }
        const auto found = sprites.find({draw.node, draw.attachment_index});
        if (found == sprites.end())
            continue;
        const auto& sprite = found->second;
        Color color = multiply_color(sprite.visual.color.value_or(Color{}), sprite.resource.tint);
        if (motion) {
            if (const auto op = motion->opacity.find(draw.node); op != motion->opacity.end()) {
                auto blended = core::blend_motion_value(
                    core::MotionProperty::Opacity, core::MotionValue{static_cast<double>(color.a)},
                    core::MotionValue{op->second.second}, op->second.first);
                if (blended)
                    color.a = static_cast<float>(std::get<double>(blended.value()));
            }
            if (const auto controller = motion->eval.controllers.find(draw.node);
                controller != motion->eval.controllers.end() && controller->second.opacity)
                color.a = static_cast<float>(*controller->second.opacity);
        }
        WorldMeshCommand command{.shape = draw.shape,
                                 .world = draw.world,
                                 .uv = sprite.visual.source_uv,
                                 .color = color,
                                 .transparent = draw.transparent || color.a < 1.0f,
                                 .surface_source = std::nullopt};
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
        command.editor_occurrence = draw.node;
#endif
        if (const auto* texture = displayed_texture(sprite)) {
            command.texture = Texture{texture->handle};
            command.texture_sampler = texture->sampler;
        }
        bind_layout_surface(command, draw, sprite, panels, materials, clock, motion, readback);
        if (const auto* mesh = std::get_if<core::Mesh>(&draw.attachment)) {
            command.primitive_mesh = !draw.layout_surface;
            command.shadows = draw.shadows;
            if (mesh->material && !draw.layout_surface) {
                auto& binding = command.material_binding.emplace();
                binding.material = *sprite.resource.material;
                binding.material_texture_overrides = sprite.texture_bindings;
                if (const auto* rect = std::get_if<Rect>(&draw.shape))
                    binding.rect = *rect;
                else
                    binding.rect = {0, 0, mesh->size.x, mesh->size.y};
                bind_sprite_material(binding, sprite.visual, sprite, world.geometry.viewport, 1.0f,
                                     clock, true);
                if (motion) {
                    const auto params = motion->material_parameters.find(draw.node);
                    if (params != motion->material_parameters.end())
                        apply_material_motion_samples(binding, params->second);
                }
                record_material_readback(readback, draw.node, binding);
                if (motion)
                    if (const auto controller = motion->eval.controllers.find(draw.node);
                        controller != motion->eval.controllers.end())
                        apply_controller_material_parameters(
                            binding, controller->second.material_parameters);
                if (sprite.resource.material_lease) {
                    const auto* definition = sprite.resource.material_lease->asset().definition;
                    if (definition) {
                        command.transparent = definition->alpha_mode == MaterialAlphaMode::Blend;
                        command.shadows.cast &= !command.transparent;
                    }
                }
            }
        }
        commands.push_back(std::move(command));
    }
    if (!output.surface) {
        QuadCommand composite;
        composite.rect = world.geometry.viewport;
        composite.surface_source = world.pass.target->surface;
        output.batch.draw(std::move(composite));
    }
}

} // namespace noveltea::stage_detail
