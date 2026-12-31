#include "stage_realizers.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/material_parameter_value.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace noveltea {

double RealizedStageFrame::CharacterModelPlayback::expression_fade_progress() const noexcept
{
    const auto duration = expression_fade_ms();
    if (!expression_from || duration <= 0)
        return 1;
    const auto progress = std::clamp(expression_fade_elapsed * 1000 / duration, 0.0, 1.0);
    return expression_transition
               ? core::compiled::ease_transition(expression_transition->easing, progress)
               : progress;
}

namespace stage_detail {

std::optional<core::CharacterModelPresentation>
displayed_character_model_semantics(const core::ModelPlaybackSampleSource& source,
                                    const RealizedStageFrame::CharacterModelPlayback& state,
                                    const core::ModelPlayback& playback)
{
    auto semantic = state.semantic;
    const auto progress = state.expression_fade_progress();
    const bool fading = progress < 1;
    if (progress >= 1 && semantic.expression.morph_blends.empty())
        return semantic;
    const std::array<core::ModelPoseCompositionStep, 3> lower_steps{
        core::ModelPoseLayerStep{1}, state.semantic.pose, core::ModelPoseLayerStep{2}};
    const auto lower = playback.compose_steps(source, lower_steps, true);
    if (!lower)
        return std::nullopt;
    auto& weights = semantic.expression.morphs;
    std::set<core::ModelMorphChannel> targets;
    for (const auto& [channel, weight] : weights)
        targets.insert(channel);
    if (fading)
        for (const auto& [channel, weight] : *state.expression_from)
            targets.insert(channel);
    for (const auto channel : targets) {
        const auto rest = source.morph_defaults.find(channel);
        if (rest == source.morph_defaults.end())
            return std::nullopt;
        const auto beneath = lower->morphs.find(channel);
        const auto base = beneath == lower->morphs.end() ? rest->second : beneath->second;
        const auto to = weights.find(channel);
        auto weight = to == weights.end() ? base : to->second;
        if (const auto blend = semantic.expression.morph_blends.find(channel);
            blend != semantic.expression.morph_blends.end())
            weight = std::lerp(base, weight, blend->second);
        if (fading) {
            const auto from = state.expression_from->find(channel);
            weight = std::lerp(from == state.expression_from->end() ? base : from->second, weight,
                               static_cast<float>(progress));
        }
        weights.insert_or_assign(channel, weight);
    }
    // The captured weights are absolute.
    semantic.expression.morph_blends.clear();
    return semantic;
}

bool sample_realized_character_model_pose(core::ModelPoseInputs& inputs,
                                          const RealizedStageFrame::CharacterModelPlayback& state,
                                          const core::ModelPlayback& playback, bool visual)
{
    if (!core::sample_character_model_playback_inputs(inputs, state.semantic, playback, visual))
        return false;
    const auto progress = state.expression_fade_progress();
    inputs.character_expression_fade.reset();
    if (!visual || progress >= 1)
        return true;
    if (state.expression_transition)
        inputs.character_expression_fade.emplace(state.expression_weights_from,
                                                 static_cast<float>(progress));
    const auto tracks =
        inputs.morph_tracks
            ? std::span<const std::vector<core::ModelMorphTrack>>(*inputs.morph_tracks)
            : std::span<const std::vector<core::ModelMorphTrack>>{};
    const core::ModelPlaybackSampleSource source{*inputs.model,
                                                 inputs.evaluator,
                                                 tracks,
                                                 inputs.morph_defaults,
                                                 {},
                                                 inputs.animation_libraries};
    auto semantic = displayed_character_model_semantics(source, state, playback);
    if (!semantic)
        return false;
    auto displayed = inputs;
    if (!core::sample_character_model_playback_inputs(displayed, *semantic, playback, true))
        return false;
    inputs.visual_clips =
        displayed.visual_clips ? std::move(*displayed.visual_clips) : std::move(displayed.clips);
    inputs.visual_clip_morphs = displayed.visual_clip_morphs
                                    ? std::move(*displayed.visual_clip_morphs)
                                    : std::move(displayed.clip_morphs);
    inputs.visual_humanoid = displayed.visual_humanoid ? std::move(*displayed.visual_humanoid)
                                                       : std::move(displayed.humanoid);
    return true;
}

core::DiagnosticResult<bool> sample_character_model_automatic(
    RealizedStageFrame::CharacterModelPlayback& state, const core::Model& model,
    const core::StageNodeKey& key, core::ModelPoseInputs& inputs,
    const core::RuntimeClockUpdate& clock, const core::SpeechSignalFrame& speech, bool reset,
    const std::optional<Vec3>& authoritative_gaze_dir)
{
    using R = core::DiagnosticResult<bool>;
    const auto fail = [] {
        return R::failure(
            {"model.character_automatic_invalid", "Invalid automatic Character Model channels."});
    };
    if (!model.playback_catalog || !inputs.model)
        return fail();
    reset |= state.reset ||
             (state.automatic_sampled_at && clock.gameplay_time < *state.automatic_sampled_at);
    const double dt = std::chrono::duration<double>(
                          elapsed_since(clock.gameplay_time, state.automatic_sampled_at))
                          .count();
    state.automatic_sampled_at = reset ? std::nullopt : std::optional{clock.gameplay_time};
    const auto& catalog = *model.playback_catalog;
    const auto tracks =
        inputs.morph_tracks
            ? std::span<const std::vector<core::ModelMorphTrack>>(*inputs.morph_tracks)
            : std::span<const std::vector<core::ModelMorphTrack>>{};
    std::map<std::uint32_t, core::TransformOverride> nodes;
    core::ModelMorphPose blink_morphs, morphs;
    std::map<std::string, float, std::less<>> expressions;
    const auto clip = [&](const std::string& name, const std::optional<std::string>& mask,
                          double time, core::MotionTrackLoop loop) {
        const auto index = model.resolve_clip(name);
        if (!index || *index >= catalog.clips.size())
            return false;
        core::ModelLayerSettings policy;
        if (mask) {
            const auto found = state.semantic.masks.find(*mask);
            if (found == state.semantic.masks.end())
                return false;
            policy.mask = found->second;
        }
        core::ModelPlayback playback;
        const auto entry =
            playback.play(model.effective_playback_catalog(),
                          {.clip = *index, .loop = loop, .layer_settings = std::move(policy)});
        if (!entry || !playback.seek(entry.value(), time))
            return false;
        const auto trs = playback.sample_clips(*inputs.model, inputs.evaluator);
        const auto weights = playback.sample_morphs(*inputs.model, tracks, inputs.morph_defaults);
        if (!trs || !weights)
            return false;
        for (std::uint32_t i = 0; i < trs->size(); ++i) {
            const auto& channels = (*trs)[i];
            if (channels == core::TransformOverride{})
                continue;
            auto& target = nodes[i];
            if (channels.position)
                target.position = channels.position;
            if (channels.rotation)
                target.rotation = channels.rotation;
            if (channels.scale)
                target.scale = channels.scale;
        }
        for (const auto& [channel, weight] : *weights)
            morphs.insert_or_assign(channel, weight);
        return true;
    };
    const auto write_weights = [&](const core::compiled::CharacterModelMorphWeights& weights,
                                   double factor, core::ModelMorphPose& output) {
        for (const auto& [name, amplitude] : weights) {
            const auto found = catalog.morph_keys.find(name);
            if (found == catalog.morph_keys.end())
                return false;
            for (const auto channel : found->second)
                output.insert_or_assign(
                    channel, static_cast<float>(std::clamp(amplitude * factor, 0.0, 1.0)));
        }
        return true;
    };
    if (const auto& blink = state.semantic.blink) {
        if (state.semantic.blink_policy == core::CharacterExpressionBlinkPolicy::Block) {
            state.blink = {};
        } else {
            const auto* name = std::get_if<std::string>(&blink->target);
            double duration =
                static_cast<double>(blink->close_ms + blink->hold_ms + blink->open_ms);
            if (name) {
                const auto index = model.resolve_clip(*name);
                if (!index || *index >= catalog.clips.size())
                    return fail();
                duration = catalog.clips[*index].duration * 1000;
            }
            const core::GazeShiftBlinkConfig gaze_config{blink->blink_on_gaze_shift,
                                                         blink->gaze_shift_threshold_deg,
                                                         blink->gaze_shift_cooldown_ms};
            const auto sample = core::step_character_blink(
                state.blink, blink->timing, duration, key, clock.gameplay_paused ? 0.0 : dt, reset,
                gaze_config, authoritative_gaze_dir);
            if (sample.active) {
                if (name) {
                    if (!clip(*name, std::nullopt, sample.elapsed_ms / 1000.0,
                              core::MotionTrackLoop::Once))
                        return fail();
                } else {
                    const auto weight = core::character_blink_weight(
                        sample, blink->close_ms, blink->hold_ms, blink->open_ms);
                    if (const auto* weights =
                            std::get_if<core::compiled::CharacterModelMorphWeights>(
                                &blink->target)) {
                        if (!write_weights(*weights, weight, blink_morphs))
                            return fail();
                    } else {
                        const auto& keys = catalog.vrm_expression_keys;
                        if (!keys)
                            return fail();
                        if (keys->contains("blink"))
                            expressions.emplace("blink", static_cast<float>(weight));
                        else if (keys->contains("blinkLeft") && keys->contains("blinkRight")) {
                            expressions.emplace("blinkLeft", static_cast<float>(weight));
                            expressions.emplace("blinkRight", static_cast<float>(weight));
                        } else
                            return fail();
                    }
                }
            }
        }
    }
    if (const auto& speaking = state.semantic.speaking) {
        const auto signal = speech.sample(state.semantic.character);
        if (const auto* weights =
                std::get_if<core::compiled::CharacterModelSpeechMorphs>(&speaking->target)) {
            const double envelope = core::step_character_speech_morph(
                state.speech_morph,
                {speaking->sync_mode, weights->attack_ms, weights->release_ms, weights->gain},
                signal, state.semantic.actor_speaking, dt, clock.gameplay_paused, reset);
            if (!reset && !write_weights(weights->weights, envelope, morphs))
                return fail();
        } else if (const auto* mouth =
                       std::get_if<core::compiled::CharacterModelClip>(&speaking->target)) {
            if (core::step_character_speech_clip(
                    state.speech_clip, speaking->sync_mode, speaking->voice_threshold, signal,
                    state.semantic.actor_speaking, dt, clock.gameplay_paused, reset) &&
                !clip(mouth->clip, mouth->layer_mask, state.speech_clip.elapsed_seconds,
                      core::MotionTrackLoop::Loop))
                return fail();
        } else {
            if (!catalog.vrm_expression_keys || !catalog.vrm_expression_keys->contains("aa"))
                return fail();
            const auto weight = core::sample_character_vrm_speech(
                state.speech_morph, speaking->sync_mode, signal, state.semantic.actor_speaking,
                clock.gameplay_paused, reset);
            if (weight > 0)
                expressions.emplace("aa", static_cast<float>(weight));
        }
    }
    const bool changed = inputs.automatic_nodes != nodes || inputs.blink_morphs != blink_morphs ||
                         inputs.automatic_morphs != morphs ||
                         inputs.automatic_expressions != expressions;
    inputs.automatic_nodes = std::move(nodes);
    inputs.blink_morphs = std::move(blink_morphs);
    inputs.automatic_morphs = std::move(morphs);
    inputs.automatic_expressions = std::move(expressions);
    return R::success(changed);
}

core::Result<void, core::Diagnostics>
collect_world_sprites(const core::WorldStageOutputFrame& world,
                      std::vector<std::pair<StageSpriteKey, core::Visual>>& visuals,
                      std::set<StageSpriteKey>& panel_material_keys, SurfacePasses& panels,
                      SurfacePasses& materials, Rect viewport,
                      core::PresentationSnapshotRevision revision, const SurfaceAllocator& surfaces,
                      const SurfacePasses& kept_panels)
{
    using Result = core::Result<void, core::Diagnostics>;
    for (const auto& draw : world.draws) {
        if (std::holds_alternative<core::WorldModelPrimitive>(draw.attachment) ||
            std::holds_alternative<core::StageText>(draw.attachment) ||
            std::holds_alternative<core::WorldParticles>(draw.attachment))
            continue;
        const StageSpriteKey key{draw.node, draw.attachment_index};
        auto panel = prepare_layout_surface(panels, materials, draw, viewport, revision, surfaces,
                                            kept_panels);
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
    if (const auto* target = std::get_if<core::SurfaceOutput>(&output.target)) {
        realized.surface_id = target->surface;
        realized.surface = surface.value();
    }
    const bool hdr = output.color_pipeline == core::ColorPipeline::Hdr;
    std::optional<StageSurfaceEffect> effect;
    if (realized.surface || hdr)
        effect.emplace();
    if (hdr) {
        effect->requested_pipeline = core::ColorPipeline::Hdr;
        effect->tone_mapping = geometry.tone_mapping;
        effect->scratch_format = RenderSurfaceFormat::Rgba16f;
    }
    StageSurfacePass pass{
        std::move(surface).value(), geometry.viewport,
        WorldMeshBatch{geometry.matrices, {}, geometry.lighting, geometry.tone_mapping},
        std::move(effect)};
    realized.world.emplace(output, std::move(geometry), std::move(pass));
    return Result::success();
}
void rebuild_world(RealizedStageOutput& output, const Sprites& sprites, const StageTexts& texts,
                   const decltype(RealizedStageFrame::models)& models, const SurfacePasses& panels,
                   SurfacePasses& materials, const Clock& clock,
                   const StageMotionNodeSamples* motion, core::StageMaterialReadback* readback,
                   core::Diagnostics* diagnostics, bool sample_media,
                   const core::MountedStage* stage)
{
    auto& world = *output.world;
    auto& batch = std::get<WorldMeshBatch>(world.pass.content);
    batch.lighting = world.geometry.lighting;
    batch.tone_mapping = world.geometry.tone_mapping;
    auto& commands = batch.commands;
    commands.clear();
    const auto unscaled =
        stage ? unscaled_clock_nodes(*stage) : std::set<core::StageOccurrenceId>{};
    const auto domain = [&](core::StageOccurrenceId node) {
        return unscaled.contains(node) ? core::LayoutClockDomain::UnscaledPresentation
                                       : core::LayoutClockDomain::Gameplay;
    };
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
            command.mtoon_clock = domain(draw.node);
            const auto slot =
                material.base_color_texture.value_or(core::PreparedModelTextureSlot{});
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
            command.model->material_expression = part->material_expression;
            if (part->material_expression) {
                if (part->material_expression->uv_transform)
                    command.model->uv_transform = *part->material_expression->uv_transform;
                if (const auto& base =
                        part->material_expression
                            ->colors[static_cast<std::size_t>(core::ModelExpressionColor::Color)])
                    command.color = {(*base)[0], (*base)[1], (*base)[2], (*base)[3]};
            }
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
            command.transparent = command.model->alpha_mode == core::ModelAlphaMode::Blend;
            command.shadows.cast &= !command.transparent;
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
            if (material.mtoon) {
                ModelMToonDraw mtoon{*material.mtoon};
                if (index) {
                    for (std::size_t i = 0; i < core::model_mtoon_texture_channels.size(); ++i) {
                        const auto texture =
                            resource.textures.find({*index, core::model_mtoon_texture_channels[i]});
                        if (texture != resource.textures.end())
                            mtoon.textures[i] = Texture{texture->second.asset().handle};
                    }
                }
                command.model->mtoon = std::move(mtoon);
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
        if (std::holds_alternative<core::WorldParticles>(draw.attachment)) {
            commands.push_back(world_particles(draw, output, motion));
            continue;
        }
        const auto found = sprites.find({draw.node, draw.attachment_index});
        if (found == sprites.end())
            continue;
        const auto& sprite = found->second;
        if (sprite.awaiting_initial_fixed_video_sample)
            continue;
        Color color = multiply_color(sprite.visual.color.value_or(Color{}), sprite.resource.tint);
        auto shape = draw.shape;
        QuadCommand sampled_sprite;
        if (const auto* texture = displayed_texture(sprite)) {
            sampled_sprite.texture = Texture{texture->handle};
            sampled_sprite.texture_sampler = texture->sampler;
        }
        if (const auto* visual = std::get_if<core::Visual>(&draw.attachment)) {
            const auto& bounds = visual->bounds;
            sampled_sprite.rect = bounds;
            sampled_sprite.color = color;
            sampled_sprite.uv = visual->source_uv;
            if (!visual->base_visible)
                sampled_sprite.color.a = 0;
            if (sprite.resource.material)
                sampled_sprite.material = *sprite.resource.material;
            sampled_sprite.material_texture_overrides = sprite.texture_bindings;
            bind_sprite_material(sampled_sprite, *visual, sprite, world.geometry.viewport, 1.0f,
                                 clock, false);
            const core::CanvasSpriteDraw local{
                draw.node,
                draw.attachment_index,
                *visual,
                {Vec2{bounds.x, bounds.y}, Vec2{bounds.x + bounds.width, bounds.y},
                 Vec2{bounds.x + bounds.width, bounds.y + bounds.height},
                 Vec2{bounds.x, bounds.y + bounds.height}},
                {}};
            auto sampled =
                sample_automatic_sprite_track(sprite, local, sampled_sprite, clock, sample_media);
            if (!sampled && diagnostics)
                core::append_diagnostics(*diagnostics, std::move(sampled).error());
            if (!sampled)
                continue;
            shape = sampled_sprite.rect;
            color = sampled_sprite.color;
        }
        if (motion) {
            if (const auto op = motion->opacity.find(draw.node); op != motion->opacity.end())
                color.a = static_cast<float>(op->second.apply(color.a));
            if (const auto controller = motion->eval.controllers.find(draw.node);
                controller != motion->eval.controllers.end() && controller->second.opacity)
                color.a = static_cast<float>(*controller->second.opacity);
        }
        WorldMeshCommand command{.shape = shape,
                                 .world = draw.world,
                                 .uv = sprite.visual.source_uv,
                                 .color = color,
                                 .transparent = draw.transparent || color.a < 1.0f,
                                 .blend_mode = draw.blend_mode,
                                 .color_matrix = draw.color_matrix,
                                 .surface_source = std::nullopt};
        command.mtoon_clock = domain(draw.node);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
        command.editor_occurrence = draw.node;
#endif
        command.texture = sampled_sprite.texture;
        command.texture_sampler = sampled_sprite.texture_sampler;
        if (std::holds_alternative<core::Visual>(draw.attachment) &&
            sampled_sprite.material.valid()) {
            command.material_binding = std::move(sampled_sprite);
            record_material_readback(readback, draw.node, *command.material_binding);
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
                    if (const auto local = motion->local_pointer.find(draw.node);
                        local != motion->local_pointer.end()) {
                        binding.local_pointer = local->second.position;
                        binding.local_pointer_state = local->second.state;
                    }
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
        const auto* visual = std::get_if<core::Visual>(&draw.attachment);
        const auto* mesh = std::get_if<core::Mesh>(&draw.attachment);
        bind_stage_surface(command,
                           visual ? visual->surface
                           : mesh ? mesh->surface
                                  : std::nullopt,
                           output);
        if (draw.grid_mesh)
            command.grid = GridSize{draw.grid_mesh->columns, draw.grid_mesh->rows};
        if (draw.deformation && command.grid)
            if (const auto* plane = std::get_if<Rect>(&shape))
                command.deformation = deformation_draw(output, draw.node, *draw.deformation,
                                                       {plane->width, plane->height}, true, motion);
        if (draw.emission)
            command.emission = emission_draw(output, draw.node, *draw.emission);
        if (draw.visual_mask)
            mask_world_draw(command, output, draw.node, *draw.visual_mask, shape);
        commands.push_back(std::move(command));
    }
    if (!output.surface) {
        QuadCommand composite;
        composite.rect = world.geometry.viewport;
        composite.surface_source = world.pass.target->surface;
        output.batch.draw(std::move(composite));
    }
}

} // namespace stage_detail
} // namespace noveltea
