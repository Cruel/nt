#include "stage_realizers.hpp"
#include "noveltea/render/material_parameter_value.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace noveltea::stage_detail {

static std::array<Vec2, 4> transformed_corners(const core::Mat4& matrix, Rect rect)
{
    const auto point = [&](float x, float y) {
        const auto p = core::transform_point(matrix, {x, y, 0});
        return Vec2{p.x, p.y};
    };
    return {point(rect.x, rect.y), point(rect.x + rect.width, rect.y),
            point(rect.x + rect.width, rect.y + rect.height), point(rect.x, rect.y + rect.height)};
}

// Moves a command from the output's logical coordinates into a group's drawing frame.
static void enter_frame(QuadCommand& command, const core::Mat4& inverse)
{
    if (command.text) {
        command.text->transform = core::multiply(inverse, command.text->transform);
        return;
    }
    if (command.particles) {
        auto& particles = *command.particles;
        particles.simulation = core::multiply(inverse, particles.simulation);
        particles.node = core::multiply(inverse, particles.node);
        // Billboards face the output, not the group.
        for (const std::size_t axis : {0u, 4u}) {
            const Vec2 v{particles.view[axis], particles.view[axis + 1]};
            const Vec2 turned{inverse[0] * v.x + inverse[4] * v.y,
                              inverse[1] * v.x + inverse[5] * v.y};
            const float length = std::hypot(turned.x, turned.y);
            if (length > 0) {
                particles.view[axis] = turned.x / length;
                particles.view[axis + 1] = turned.y / length;
            }
        }
    }
    if (!command.affine_corners) {
        command.affine_corners = transformed_corners(inverse, command.rect);
        return;
    }
    for (auto& corner : *command.affine_corners) {
        const auto p = core::transform_point(inverse, {corner.x, corner.y, 0});
        corner = {p.x, p.y};
    }
}

// Texels kept clear around a blurred group, so that taps at its edge read nothing.
static constexpr float blur_margin = 6;

// A bounded group keeps its whole rectangle on the surface, even the part outside the viewport.
// Grow the allocation toward one texel per pixel, within twice the viewport on each axis.
// `reach` is the blur footprint to keep around it, in the group's drawing frame.
static Rect group_surface_area(const core::CanvasStageOutputFrame& geometry,
                               core::StageOccurrenceId node, float reach)
{
    auto area = geometry.viewport;
    if (reach > 0) {
        area.width += 2 * (reach + blur_margin);
        area.height += 2 * (reach + blur_margin);
    }
    const auto found = geometry.groups.find(node);
    if (found == geometry.groups.end() || !found->second.bounds)
        return area;
    auto bounds = *found->second.bounds;
    bounds.width += 2 * reach;
    bounds.height += 2 * reach;
    const auto corners = transformed_corners(found->second.frame, bounds);
    const auto length = [&](std::size_t to) {
        return std::hypot(corners[to].x - corners[0].x, corners[to].y - corners[0].y);
    };
    area.width = std::clamp(length(1), area.width, area.width * 2);
    area.height = std::clamp(length(3), area.height, area.height * 2);
    return area;
}

core::Result<void, core::Diagnostics> prepare_effect_images(RealizedStageOutput& output,
                                                            const core::MountedStage& stage,
                                                            SpriteResourceResolver& resources)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto prepare = [&](const core::MountedStageNode& node, const core::AssetId& image,
                             std::string_view context, auto& prepared, const char* code,
                             const char* message) -> Result {
        // The Engine2D request keeps stored bytes: effect maps are linear data, never sRGB color.
        auto resource = resources.resolve(
            image, std::nullopt, std::string(context) + std::to_string(node.occurrence.number()));
        if (!resource)
            return Result::failure(std::move(resource).error());
        if (!resource.value().texture)
            return failure<void>(code, message);
        prepared.insert_or_assign(node.occurrence, std::move(resource).value());
        return Result::success();
    };
    for (const auto& node : stage.nodes) {
        if (const auto* effects = core::stage_compositing(node.attachments);
            effects && effects->emission && effects->emission->mask)
            if (auto result = prepare(node, effects->emission->mask->image, "stage/emission/",
                                      output.emission_masks, "stage.emission_mask_missing",
                                      "Emission Mask image is not resident");
                !result)
                return result;
        if (const auto* mask = core::stage_visual_mask(node.attachments); mask && mask->image())
            if (auto result =
                    prepare(node, *mask->image(), "stage/mask/", output.visual_masks,
                            "stage.visual_mask_missing", "Visual Mask image is not resident");
                !result)
                return result;
        if (const auto* deformation = core::stage_deformation(node.attachments);
            deformation && deformation->influence)
            if (auto result =
                    prepare(node, deformation->influence->image, "stage/deformation/",
                            output.deformation_weights, "stage.deformation_weights_missing",
                            "Deformation influence image is not resident");
                !result)
                return result;
    }
    return Result::success();
}

DeformationDraw deformation_draw(const RealizedStageOutput& output, core::StageOccurrenceId node,
                                 const core::Deformation& deformation, Vec2 size, bool y_up,
                                 const StageMotionNodeSamples* motion)
{
    double seconds = 0;
    std::optional<Vec2> pointer_uv;
    if (motion) {
        if (const auto found = motion->deformation_seconds.find(node);
            found != motion->deformation_seconds.end())
            seconds = found->second;
        if (const auto found = motion->deformation_pointer_uv.find(node);
            found != motion->deformation_pointer_uv.end())
            pointer_uv = found->second;
    }
    const auto sample = core::sample_deformation(deformation, size, seconds, y_up, pointer_uv);
    DeformationDraw draw{.offset = sample.offset,
                         .reach = sample.reach,
                         .lever = sample.lever,
                         .transform = sample.transform,
                         .curve = sample.curve,
                         .depth = sample.depth,
                         .depth_reach = sample.depth_reach};
    if (deformation.influence) {
        draw.weighted = true;
        draw.channel = deformation.influence->channel;
        if (const auto found = output.deformation_weights.find(node);
            found != output.deformation_weights.end() && found->second.texture) {
            draw.weights = Texture{found->second.texture->handle};
            if (found->second.texture_lease)
                found->second.texture_lease->mark_used_on_owner();
        }
    }
    return draw;
}

EmissionDraw emission_draw(const RealizedStageOutput& output, core::StageOccurrenceId node,
                           const core::Emission& emission)
{
    EmissionDraw draw{emission.tint, emission.strength};
    if (emission.mask) {
        draw.channel = emission.mask->channel;
        draw.mask.emplace();
        if (const auto found = output.emission_masks.find(node);
            found != output.emission_masks.end() && found->second.texture) {
            draw.mask = Texture{found->second.texture->handle};
            if (found->second.texture_lease)
                found->second.texture_lease->mark_used_on_owner();
        }
    }
    return draw;
}

static VisualMaskDraw visual_mask_draw(const RealizedStageOutput& output,
                                       core::StageOccurrenceId node, const core::VisualMask& mask,
                                       const core::VisualMaskRows& rows)
{
    VisualMaskDraw draw{.u = rows.u,
                        .v = rows.v,
                        .channel = mask.channel,
                        .coverage = mask.coverage,
                        .invert = mask.invert,
                        .cutoff = mask.cutoff,
                        .feather = mask.feather};
    if (const auto* source = mask.surface()) {
        if (const auto* lease = find_stage_surface(output, *source, output))
            draw.surface = (*lease)->surface;
        const auto uv = core::reflect_surface_uv(*source, {0, 0, 1, 1});
        draw.u = {draw.u[0] * uv.width, draw.u[1] * uv.width, draw.u[2] * uv.width + uv.x};
        draw.v = {draw.v[0] * uv.height, draw.v[1] * uv.height, draw.v[2] * uv.height + uv.y};
        return draw;
    }
    if (const auto found = output.visual_masks.find(node);
        found != output.visual_masks.end() && found->second.texture) {
        draw.texture = Texture{found->second.texture->handle};
        if (found->second.texture_lease)
            found->second.texture_lease->mark_used_on_owner();
    }
    return draw;
}

static VisualMaskDraw canvas_visual_mask(const RealizedStageOutput& output,
                                         core::StageOccurrenceId node, const core::VisualMask& mask,
                                         Rect bounds, Rect fit)
{
    const bool local = mask.coordinates == stage_node_registry::VisualMaskCoordinates::local;
    const Vec2 size = local ? Vec2{bounds.width, bounds.height}
                            : Vec2{bounds.width * fit.width, bounds.height * fit.height};
    auto rows = core::visual_mask_rows(mask, size, false);
    if (local)
        for (auto* row : {&rows.u, &rows.v}) {
            (*row)[2] += (*row)[0] * fit.x + (*row)[1] * fit.y;
            (*row)[0] *= fit.width;
            (*row)[1] *= fit.height;
        }
    auto draw = visual_mask_draw(output, node, mask, rows);
    draw.canvas_local = local;
    return draw;
}

static VisualMaskDraw world_visual_mask(const RealizedStageOutput& output,
                                        core::StageOccurrenceId node, const core::VisualMask& mask,
                                        const core::WorldPrimitive& shape)
{
    Rect bounds;
    if (const auto* rect = std::get_if<Rect>(&shape))
        bounds = *rect;
    else {
        const auto& box = std::get<core::InputBox>(shape);
        bounds = {box.minimum.x, box.minimum.y, box.maximum.x - box.minimum.x,
                  box.maximum.y - box.minimum.y};
    }
    auto rows = core::visual_mask_rows(mask, {bounds.width, bounds.height}, true);
    const bool local = mask.coordinates == stage_node_registry::VisualMaskCoordinates::local;
    if (local)
        for (auto* row : {&rows.u, &rows.v}) {
            // Node-local y points up; the base rectangle starts at its top edge.
            (*row)[2] +=
                (*row)[1] * (1 + bounds.y / bounds.height) - (*row)[0] * bounds.x / bounds.width;
            (*row)[0] /= bounds.width;
            (*row)[1] /= -bounds.height;
        }
    auto draw = visual_mask_draw(output, node, mask, rows);
    draw.from_position = local;
    return draw;
}

// Without its mask a draw must not show, so authoring previews see a flat stand-in instead.
static bool missing_mask(const RealizedStageOutput& output, const core::VisualMask& mask)
{
    return mask.surface() && !find_stage_surface(output, *mask.surface(), output);
}

void mask_canvas_draw(QuadCommand& command, const RealizedStageOutput& output,
                      core::StageOccurrenceId node, const core::VisualMask& mask, Rect bounds,
                      Rect fit)
{
    if (!missing_mask(output, mask)) {
        command.visual_mask = canvas_visual_mask(output, node, mask, bounds, fit);
        return;
    }
    QuadCommand placeholder;
    placeholder.rect = command.rect;
    placeholder.depth = command.depth;
    placeholder.layer = command.layer;
    placeholder.rotation_degrees = command.rotation_degrees;
    placeholder.rotation_origin = command.rotation_origin;
    placeholder.affine_corners = command.affine_corners;
    placeholder.clip = command.clip;
    placeholder.color = missing_mask_color;
    command = std::move(placeholder);
}

void mask_world_draw(WorldMeshCommand& command, const RealizedStageOutput& output,
                     core::StageOccurrenceId node, const core::VisualMask& mask,
                     const core::WorldPrimitive& shape)
{
    if (!missing_mask(output, mask)) {
        command.visual_mask = world_visual_mask(output, node, mask, shape);
        return;
    }
    command.material_binding.reset();
    command.surface_source.reset();
    command.color_matrix.reset();
    command.emission.reset();
    command.texture = {};
    command.color = missing_mask_color;
    command.blend_mode = stage_node_registry::default_blend_mode;
    command.transparent = true;
    command.shadows = {};
}

core::Result<void, core::Diagnostics>
prepare_canvas(RealizedStageOutput& realized, const core::MountedStage& stage,
               const core::StageOutputSnapshot& output,
               std::span<const RealizedStageOutput> previous, SpriteResourceResolver& resources,
               const SurfaceAllocator& surfaces, const SurfaceAllocator& group_surfaces,
               const std::set<core::StageOccurrenceId>& blur_writers)
{
    using Result = core::Result<void, core::Diagnostics>;
    // A flattened group is a painter-order atom. All descendants are
    // captured by their nearest flattened ancestor, even when their own
    // plane or painter order would otherwise interleave with other nodes.
    std::map<core::StageOccurrenceId, bool> visible;
    std::set<core::StageOccurrenceId> controlled;
    std::map<core::StageOccurrenceId, std::optional<core::StageOccurrenceId>> containing;
    std::map<core::StageOccurrenceId, std::size_t> depths;
    std::map<core::StageOccurrenceId, float> reaches;
    std::size_t blurred = 0;
    for (const auto& node : stage.nodes) {
        realized.node_order.emplace(node.occurrence, realized.node_order.size());
        const auto parent_visibility = node.parent ? visible.find(*node.parent) : visible.end();
        if ((node.parent && controlled.contains(*node.parent)) ||
            std::ranges::any_of(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<core::StageControllerAttachment>(attachment);
            }))
            controlled.insert(node.occurrence);
        const bool shown =
            (node.visible || controlled.contains(node.occurrence)) &&
            (!node.parent || (parent_visibility != visible.end() && parent_visibility->second));
        visible.emplace(node.occurrence, shown);
        std::optional<core::StageOccurrenceId> group;
        if (node.parent) {
            const auto parent = containing.find(*node.parent);
            if (parent != containing.end())
                group = parent->second;
        }
        if (shown && node.flatten) {
            if (!surfaces)
                return failure<void>("stage.surface_allocator_unavailable",
                                     "Flatten requires a color surface allocator");
            const auto outer_depth = group ? depths.find(*group) : depths.end();
            const auto depth = outer_depth == depths.end() ? 1 : outer_depth->second + 1;
            if (depth > maximum_flatten_depth)
                return failure<void>("stage.flatten_depth_capacity",
                                     "Canvas groups can flatten at most four levels deep");
            depths.emplace(node.occurrence, depth);
            const float radius = core::stage_blur_radius(node.attachments);
            // A runtime writer must never need more than what is reserved here.
            const auto range = blur_writers.contains(node.occurrence)
                                   ? unbounded_stage_blur
                                   : StageBlurRange{radius, radius};
            if (range.maximum > 0 && ++blurred > maximum_blurred_groups)
                return failure<void>("stage.blur_group_capacity",
                                     "One output can blur at most four Canvas groups");
            // Content outside the output still spreads into it, through every blurred ancestor
            // that shares this frame.
            const auto outer_reach =
                group && !node.flatten_bounds ? reaches.find(*group) : reaches.end();
            const float reach =
                range.maximum + (outer_reach == reaches.end() ? 0.0f : outer_reach->second);
            reaches.emplace(node.occurrence, node.flatten_bounds ? 0.0f : reach);
            const auto area = group_surface_area(realized.geometry, node.occurrence, reach);
            auto surface = group_surfaces(area);
            if (!surface)
                return Result::failure(std::move(surface).error());
            if (!surface.value())
                return failure<void>("stage.surface_allocator_invalid",
                                     "Flatten allocator returned an empty lease");
            QuadCommand composite;
            composite.rect = realized.geometry.viewport;
            composite.surface_source = surface.value()->surface;
            composite.blend_mode = core::stage_blend_mode(node.attachments);
            composite.color_matrix = core::stage_color_matrix(node.attachments);
            if (const auto found = realized.geometry.groups.find(node.occurrence);
                found != realized.geometry.groups.end() && found->second.emission)
                composite.emission =
                    emission_draw(realized, node.occurrence, *found->second.emission);
            if (const auto* mask = core::stage_visual_mask(node.attachments))
                mask_canvas_draw(composite, realized, node.occurrence, *mask,
                                 node.flatten_bounds.value_or(realized.geometry.viewport));
            if (node.grid_mesh)
                composite.grid = GridSize{node.grid_mesh->columns, node.grid_mesh->rows};
            RealizedStageOutput::Group entry{
                node.occurrence,      group, node.canvas, std::move(surface).value(),
                std::move(composite), {},    {}};
            entry.blur_radius = radius;
            entry.blur_range = range;
            // The allocator rounds the padded area up. Undo that through the output, which is a
            // whole number of raster pixels, so that group texels line up with them.
            const auto raster_scale = [](std::uint16_t texels, float padded, float viewport) {
                return std::floor(double(texels) * viewport / padded + 1e-3) / viewport;
            };
            const auto [width, height] =
                std::pair{realized.geometry.viewport.width, realized.geometry.viewport.height};
            entry.raster_scale = {
                static_cast<float>(raster_scale(entry.surface->extent.width, area.width, width)),
                static_cast<float>(
                    raster_scale(entry.surface->extent.height, area.height, height))};
            if (const auto* deformation = core::stage_deformation(node.attachments);
                deformation && node.flatten_bounds) {
                entry.deformation = *deformation;
                entry.deformation_size = {node.flatten_bounds->width, node.flatten_bounds->height};
            }
            if (node.flatten_material) {
                const auto& application = *node.flatten_material;
                entry.application = application;
                if (!previous.empty()) {
                    for (const auto& old_output : previous) {
                        if (old_output.geometry.stage != realized.geometry.stage ||
                            old_output.geometry.camera != realized.geometry.camera)
                            continue;
                        const auto old =
                            std::ranges::find_if(old_output.groups, [&](const auto& value) {
                                return value.node == node.occurrence &&
                                       value.application == entry.application;
                            });
                        if (old != old_output.groups.end()) {
                            entry.started_at = old->started_at;
                            break;
                        }
                    }
                }
                auto material =
                    resources.resolve(std::nullopt, application.material,
                                      "stage/flatten/" + std::to_string(node.occurrence.number()));
                if (!material)
                    return Result::failure(std::move(material).error());
                entry.material = std::move(material).value();
                if (!entry.material.material)
                    return failure<void>("stage.flatten_material_missing",
                                         "Flatten Material was not prepared");
                entry.composite.material = *entry.material.material;
                for (const auto& texture : application.textures) {
                    auto resource =
                        resources.resolve(texture.source, std::nullopt, "stage/flatten");
                    if (!resource)
                        return Result::failure(std::move(resource).error());
                    if (!resource.value().texture || !resource.value().texture_lease)
                        return failure<void>("stage.flatten_texture_missing",
                                             "Flatten Material texture has no resident lease");
                    entry.composite.material_texture_overrides.push_back(
                        {texture.name, resource.value().texture->path,
                         resource.value().texture->sampler});
                    entry.texture_leases.push_back(*resource.value().texture_lease);
                }
                for (const auto& parameter : application.parameters) {
                    std::optional<ShaderUniformValue> value;
                    if (const auto* literal =
                            std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                                &parameter.source)) {
                        value = render_material_parameter_value(literal->value);
                    } else if (const auto* facet = std::get_if<
                                   core::compiled::MaterialApplicationStandardFacetSource>(
                                   &parameter.source)) {
                        using Facet = core::compiled::MaterialApplicationStandardFacet;
                        float scalar = 0;
                        switch (facet->facet) {
                        case Facet::OccurrenceTime:
                            break;
                        case Facet::PaintWidth:
                        case Facet::ViewportWidth:
                            scalar = realized.geometry.viewport.width;
                            break;
                        case Facet::PaintHeight:
                        case Facet::ViewportHeight:
                            scalar = realized.geometry.viewport.height;
                            break;
                        case Facet::CameraZoom:
                            scalar = realized.geometry.camera_zoom;
                            break;
                        }
                        value = ShaderUniformValue{scalar};
                    }
                    if (!value)
                        return failure<void>("stage.flatten_parameter_invalid",
                                             "Flatten Material parameter is unresolved or invalid");
                    entry.composite.material_uniform_overrides.push_back({parameter.name, *value});
                }
            }
            realized.groups.push_back(std::move(entry));
            group = node.occurrence;
        }
        containing.emplace(node.occurrence, group);
        if (group)
            realized.sprite_groups.emplace(node.occurrence, *group);
    }
    if (!realized.groups.empty()) {
        using Rank = std::tuple<core::PresentationPlane, std::int32_t, std::size_t>;
        std::map<core::StageOccurrenceId, std::vector<Rank>> ranks;
        for (const auto& node : stage.nodes) {
            const auto order = realized.node_order.find(node.occurrence);
            if (order == realized.node_order.end())
                continue;
            std::vector<Rank> rank{{node.canvas.plane, node.canvas.painter_order, order->second}};
            const auto parent = containing.find(node.occurrence);
            auto group = parent != containing.end() ? parent->second : std::nullopt;
            if (group == node.occurrence) {
                const auto own = std::ranges::find_if(
                    realized.groups, [&](const auto& entry) { return entry.node == *group; });
                group = own == realized.groups.end() ? std::nullopt : own->parent;
            }
            if (group) {
                const auto enclosing = ranks.find(*group);
                if (enclosing != ranks.end())
                    rank.insert(rank.begin(), enclosing->second.begin(), enclosing->second.end());
            }
            ranks.emplace(node.occurrence, std::move(rank));
        }
        // Compare the same hierarchical painter keys used by composition.
        std::stable_sort(realized.geometry.regions.begin(), realized.geometry.regions.end(),
                         [&](const auto& a, const auto& b) {
                             const auto left = ranks.find(a.node), right = ranks.find(b.node);
                             return left != ranks.end() && right != ranks.end() &&
                                    left->second > right->second;
                         });
    }
    const auto* surface_target = std::get_if<core::SurfaceOutput>(&output.target);
    const bool hdr_viewport = !surface_target && output.color_pipeline == core::ColorPipeline::Hdr;
    if (surface_target || hdr_viewport) {
        if (!surfaces)
            return failure<void>("stage.surface_allocator_unavailable",
                                 "Camera output requires a color surface allocator");
        auto surface = surfaces(realized.geometry.viewport);
        if (!surface)
            return Result::failure(std::move(surface).error());
        if (!surface.value())
            return failure<void>("stage.surface_allocator_invalid",
                                 "Camera output allocator returned an empty lease");
        if (surface_target) {
            realized.surface_id = surface_target->surface;
            realized.surface = std::move(surface).value();
        } else {
            // Consumers treat `surface` as an offscreen feed and never put it on screen.
            realized.filtered_canvas_viewport = std::move(surface).value();
        }
    }
    return Result::success();
}
StageTextPaint stage_text_paint(const core::StageText& text, const PreparedStageText& prepared,
                                core::StageOccurrenceId node, const core::Mat4& transform,
                                const Clock& clock, const StageMotionNodeSamples* motion,
                                bool world)
{
    StageTextPaint paint{.layout = prepared.layout,
                         .transform = transform,
                         .reveal = text.reveal,
                         .feather = text.reveal_feather_glyphs,
                         .world_depth = world,
                         .material_resources = prepared.material_resources};
    if (clock)
        paint.time_seconds = std::chrono::duration<double>(clock->gameplay_time).count();
    if (motion) {
        if (const auto found = motion->text_reveal.find(node); found != motion->text_reveal.end())
            paint.reveal = found->second;
        if (const auto found = motion->opacity.find(node); found != motion->opacity.end()) {
            auto blended = core::blend_motion_value(core::MotionProperty::Opacity, 1.0,
                                                    found->second.second, found->second.first);
            if (blended)
                paint.opacity = static_cast<float>(std::get<double>(blended.value()));
        }
    }
    if (prepared.preview_pages) {
        paint.reveal = prepared.preview_playback.state.reveal_progress;
        paint.source_range_reveal = true;
        paint.opacity *= prepared.preview_playback.state.alpha;
    }
    if (motion)
        if (const auto controller = motion->eval.controllers.find(node);
            controller != motion->eval.controllers.end()) {
            if (controller->second.text_reveal)
                paint.reveal = *controller->second.text_reveal;
            if (controller->second.opacity)
                paint.opacity = static_cast<float>(*controller->second.opacity);
        }
    for (const auto& font : prepared.fonts)
        font.mark_used_on_owner();
    return paint;
}

QuadCommand canvas_text(const core::CanvasSpriteDraw& draw, const PreparedStageText& prepared,
                        const Clock& clock, const StageMotionNodeSamples* motion)
{
    QuadCommand command;
    command.rect = draw.visual.bounds;
    command.affine_corners = draw.corners;
    command.text =
        stage_text_paint(*draw.text, prepared, draw.node, draw.projected, clock, motion, false);
    command.text->culled = draw.text_culled;
    command.clip = draw.clip;
    return command;
}

static float particle_opacity(core::StageOccurrenceId node, const StageMotionNodeSamples* motion)
{
    if (!motion)
        return 1;
    if (const auto controller = motion->eval.controllers.find(node);
        controller != motion->eval.controllers.end() && controller->second.opacity)
        return static_cast<float>(*controller->second.opacity);
    if (const auto found = motion->opacity.find(node); found != motion->opacity.end())
        if (const auto blended = core::blend_motion_value(
                core::MotionProperty::Opacity, 1.0, found->second.second, found->second.first))
            return static_cast<float>(std::get<double>(blended.value()));
    return 1;
}

static ParticleDraw particle_draw(const RealizedStageOutput& output, core::StageOccurrenceId node,
                                  const StageMotionNodeSamples* motion)
{
    ParticleDraw particles;
    if (const auto found = output.particles.find(node); found != output.particles.end())
        particles.source = found->second;
    particles.opacity = particle_opacity(node, motion);
    return particles;
}

void place_canvas_particles(ParticleDraw& particles, const core::Mat4& node,
                            const core::Mat4& canvas_view)
{
    particles.node = node;
    particles.simulation = !particles.source || particles.source->local_space ? node : canvas_view;
}

QuadCommand canvas_particles(const core::CanvasSpriteDraw& draw, const RealizedStageOutput& output,
                             const StageMotionNodeSamples* motion)
{
    QuadCommand command;
    command.rect = draw.visual.bounds;
    command.affine_corners = draw.corners;
    command.blend_mode = draw.blend_mode;
    command.clip = draw.clip;
    command.particles = particle_draw(output, draw.node, motion);
    command.particles->view = canvas_particle_view;
    command.particles->node = draw.projected;
    command.particles->simulation = *draw.particles;
    if (draw.visual_mask) {
        if (missing_mask(output, *draw.visual_mask)) {
            command.particles->source = nullptr;
            return command;
        }
        const auto& bounds = draw.visual.bounds;
        command.visual_mask =
            canvas_visual_mask(output, draw.node, *draw.visual_mask, bounds, {0, 0, 1, 1});
        if (command.visual_mask->canvas_local) {
            // There is one mask over the Node, not one per particle quad.
            for (auto* row : {&command.visual_mask->u, &command.visual_mask->v})
                (*row)[2] -= (*row)[0] * bounds.x + (*row)[1] * bounds.y;
            command.visual_mask->canvas_local = false;
            command.visual_mask->from_position = true;
        }
    }
    return command;
}

void place_world_particles(ParticleDraw& particles, const core::WorldDraw& draw,
                           const core::CameraProjection& projection, const core::Mat4& camera_world)
{
    const auto axis = [&](std::size_t column) {
        const auto* v = &camera_world[column * 4];
        const float length = std::hypot(v[0], v[1], v[2]);
        return length > 0 ? Vec3{v[0] / length, v[1] / length, v[2] / length} : Vec3{};
    };
    const auto right = axis(0), up = axis(1), back = axis(2);
    const bool perspective = std::holds_alternative<core::Perspective3D>(projection);
    particles.view = {right.x, right.y, right.z, 0, up.x, up.y, up.z, 0, back.x, back.y, back.z, 0};
    if (perspective)
        std::ranges::copy(std::array{camera_world[12], camera_world[13], camera_world[14], 1.f},
                          particles.view.begin() + 8);
    particles.node = draw.world;
    particles.simulation = std::get<core::WorldParticles>(draw.attachment).local_space
                               ? draw.world
                               : core::identity_matrix;
}

WorldMeshCommand world_particles(const core::WorldDraw& draw, const RealizedStageOutput& output,
                                 const StageMotionNodeSamples* motion)
{
    WorldMeshCommand command{.shape = draw.shape,
                             .world = draw.world,
                             .transparent = true,
                             .blend_mode = draw.blend_mode,
                             .surface_source = std::nullopt};
    const auto& geometry = output.world->geometry;
    command.particles = particle_draw(output, draw.node, motion);
    place_world_particles(*command.particles, draw, geometry.projection, geometry.camera_world);
    if (draw.visual_mask) {
        if (missing_mask(output, *draw.visual_mask))
            command.particles->source = nullptr;
        else
            command.visual_mask =
                world_visual_mask(output, draw.node, *draw.visual_mask, draw.shape);
    }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    command.editor_occurrence = draw.node;
#endif
    return command;
}

void refresh_canvas_groups(RealizedStageOutput& output, const StageMotionNodeSamples* motion)
{
    for (auto& group : output.groups) {
        core::LocalPointerSample sample;
        if (motion)
            if (const auto local = motion->local_pointer.find(group.node);
                local != motion->local_pointer.end())
                sample = local->second;
        group.composite.local_pointer = sample.position;
        group.composite.local_pointer_state = sample.state;
        if (const auto found = output.geometry.groups.find(group.node);
            found != output.geometry.groups.end()) {
            const auto& sampled = found->second;
            group.blur_radius = std::min(sampled.blur_radius, group.blur_range.maximum);
            if (sampled.emission && group.composite.emission)
                group.composite.emission = emission_draw(output, group.node, *sampled.emission);
            // A stand-in for an absent mask keeps no mask to update.
            if (sampled.visual_mask && group.composite.visual_mask)
                group.composite.visual_mask = canvas_visual_mask(
                    output, group.node, *sampled.visual_mask,
                    sampled.bounds.value_or(output.geometry.viewport), {0, 0, 1, 1});
            if (sampled.deformation && group.deformation)
                group.deformation = sampled.deformation;
        }
        if (group.deformation)
            group.composite.deformation = deformation_draw(output, group.node, *group.deformation,
                                                           group.deformation_size, false, motion);
    }
}

void rebuild_canvas(RealizedStageOutput& output, Sprites& sprites, const StageTexts& texts,
                    Size viewport, const Clock& clock, core::Diagnostics& diagnostics,
                    bool sample_media, const StageMotionNodeSamples* motion,
                    core::StageMaterialReadback* readback)
{
    refresh_canvas_groups(output, motion);
    for (auto& group : output.groups) {
        group.controller_parameters.clear();
        group.motion_parameters.clear();
        if (motion && group.application)
            if (const auto found = motion->material_parameters.find(group.node);
                found != motion->material_parameters.end())
                group.motion_parameters = found->second;
        if (motion && group.application)
            if (const auto found = motion->eval.controllers.find(group.node);
                found != motion->eval.controllers.end())
                group.controller_parameters = found->second.material_parameters;
    }
    for (const auto& draw : output.geometry.sprites) {
        if (draw.text) {
            const auto found = texts.find({draw.node, draw.attachment_index});
            if (found != texts.end())
                output.batch.draw(canvas_text(draw, found->second, clock, motion));
            continue;
        }
        if (draw.particles) {
            output.batch.draw(canvas_particles(draw, output, motion));
            continue;
        }
        const auto found = sprites.find({draw.node, draw.attachment_index});
        if (found == sprites.end())
            continue;
        auto& sprite = found->second;
        if (sprite.awaiting_initial_fixed_video_sample)
            continue;
        auto command = canvas_sprite(draw, sprite, output.geometry, viewport, clock, diagnostics,
                                     sample_media, motion, readback);
        bind_stage_surface(command, draw.visual.surface, output);
        if (draw.emission)
            command.emission = emission_draw(output, draw.node, *draw.emission);
        if (draw.visual_mask)
            mask_canvas_draw(command, output, draw.node, *draw.visual_mask, draw.visual.bounds,
                             sprite.resource.video_content_rect.value_or(Rect{0, 0, 1, 1}));
        if (draw.deformation) {
            const auto fit = sprite.resource.video_content_rect.value_or(Rect{0, 0, 1, 1});
            command.deformation = deformation_draw(
                output, draw.node, *draw.deformation,
                {draw.visual.bounds.width * fit.width, draw.visual.bounds.height * fit.height},
                false, motion);
        }
        output.input_transforms_sampled |= output.geometry.admits_input && command.affine_corners &&
                                           *command.affine_corners != draw.corners;
        output.batch.draw(std::move(command));
    }
}
void sample_output_postprocess(const RealizedStageFrame& frame, RealizedStageOutput& output,
                               const Clock& clock)
{
    auto& effect = output.world ? output.world->pass.effect : output.output_effect;
    if (!effect || effect->postprocess.size() != output.postprocess_passes.size())
        return;
    const auto& target = output.world     ? output.world->pass.target
                         : output.surface ? output.surface
                                          : output.filtered_canvas_viewport;
    float zoom = output.geometry.camera_zoom;
    if (output.world) {
        const auto& controllers = frame.ambient_samples.eval.controllers;
        const auto controller = controllers.find(output.geometry.camera);
        zoom = controller == controllers.end() ? 1 : controller->second.camera_zoom.value_or(1);
    }
    const auto epoch = frame.output_clocks.find(output.geometry.stage);
    for (std::size_t i = 0; i < output.postprocess_passes.size(); ++i) {
        const auto& pass = output.postprocess_passes[i];
        auto& uniforms = effect->postprocess[i].material_uniform_overrides;
        uniforms.clear();
        for (const auto& parameter : pass.parameters) {
            if (const auto* literal = std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                    &parameter.source)) {
                if (const auto value = render_material_parameter_value(literal->value))
                    uniforms.push_back({parameter.name, *value});
                continue;
            }
            const auto* standard =
                std::get_if<core::compiled::MaterialApplicationStandardFacetSource>(
                    &parameter.source);
            if (!standard)
                continue;
            using Facet = core::compiled::MaterialApplicationStandardFacet;
            float scalar = 0;
            switch (standard->facet) {
            case Facet::OccurrenceTime:
                if (clock && epoch != frame.output_clocks.end()) {
                    const auto wide = pass.material_wide.find(parameter.name);
                    const bool unscaled =
                        wide == pass.material_wide.end()
                            ? pass.clock == core::LayoutClockDomain::UnscaledPresentation
                            : wide->second == core::MaterialClockPolicy::UnscaledPresentation;
                    scalar = std::chrono::duration<float>(
                                 elapsed_since(unscaled ? clock->unscaled_presentation_time
                                                        : clock->gameplay_time,
                                               unscaled ? epoch->second.unscaled_start
                                                        : epoch->second.gameplay_start))
                                 .count();
                }
                break;
            case Facet::PaintWidth:
                scalar = output.geometry.viewport.width;
                break;
            case Facet::PaintHeight:
                scalar = output.geometry.viewport.height;
                break;
            case Facet::ViewportWidth:
                scalar = target ? static_cast<float>(target->extent.width) : 0;
                break;
            case Facet::ViewportHeight:
                scalar = target ? static_cast<float>(target->extent.height) : 0;
                break;
            case Facet::CameraZoom:
                scalar = zoom;
                break;
            }
            uniforms.push_back({parameter.name, ShaderUniformValue{scalar}});
        }
    }
}

void sample_canvas_groups(RealizedStageOutput& output, const core::RuntimeClockUpdate& clock)
{
    for (auto& group : output.groups) {
        if (!group.application)
            continue;
        if (!group.started_at)
            group.started_at = clock.gameplay_time;
        for (const auto& parameter : group.application->parameters) {
            const auto* facet = std::get_if<core::compiled::MaterialApplicationStandardFacetSource>(
                &parameter.source);
            if (!facet ||
                facet->facet != core::compiled::MaterialApplicationStandardFacet::OccurrenceTime)
                continue;
            auto uniform = std::ranges::find_if(
                group.composite.material_uniform_overrides,
                [&](const auto& value) { return value.name == parameter.name; });
            if (uniform != group.composite.material_uniform_overrides.end())
                uniform->value = std::chrono::duration<float>(
                                     elapsed_since(clock.gameplay_time, group.started_at))
                                     .count();
        }
    }
}

} // namespace noveltea::stage_detail

namespace noveltea {

namespace {

Rect inflated(Rect rect, float reach)
{
    return {rect.x - reach, rect.y - reach, rect.width + 2 * reach, rect.height + 2 * reach};
}

Rect intersection(Rect a, Rect b)
{
    const float left = std::max(a.x, b.x), top = std::max(a.y, b.y);
    return {left, top, std::max(0.0f, std::min(a.x + a.width, b.x + b.width) - left),
            std::max(0.0f, std::min(a.y + a.height, b.y + b.height) - top)};
}

bool empty(Rect rect) { return !(rect.width > 0 && rect.height > 0); }

// Where a blurred group is drawn on its surface, in its drawing frame.
struct BlurLayout {
    Rect surface;        // The whole surface.
    Rect footprint;      // The part that can hold filtered color.
    Vec2 density;        // Surface texels per logical pixel.
    float projected = 0; // Radius in raster pixels, before any surface limit.
};

std::optional<BlurLayout> blur_layout(const RealizedStageOutput::Group& group,
                                      const core::CanvasGroupFrame& frame, bool local, Rect content)
{
    const auto& m = frame.frame;
    const Vec2 projection{
        local ? std::hypot(m[0], m[1]) * group.raster_scale.x : group.raster_scale.x,
        local ? std::hypot(m[4], m[5]) * group.raster_scale.y : group.raster_scale.y};
    const float radius = group.blur_radius;
    const auto fit = [&](std::uint16_t texels, float length, float wanted) {
        const float available = std::max(texels - 2 * stage_detail::blur_margin, texels * 0.5f);
        return std::min(wanted, available / (length + 2 * radius));
    };
    // One texel per raster pixel, so the radius tiers match what is filtered.
    BlurLayout result;
    const auto extent = group.surface->extent;
    result.density = {fit(extent.width, content.width, projection.x),
                      fit(extent.height, content.height, projection.y)};
    result.projected = radius * std::max(projection.x, projection.y);
    const auto [dx, dy] = result.density;
    if (!(dx > 0) || !(dy > 0))
        return std::nullopt;
    const Vec2 pad{(std::ceil(radius * dx) + 4) / dx, (std::ceil(radius * dy) + 4) / dy};
    Vec2 origin{content.x - pad.x, content.y - pad.y};
    // Keep unbounded content on the output's pixel grid.
    if (!local)
        origin = {std::floor(origin.x * dx) / dx, std::floor(origin.y * dy) / dy};
    result.surface = {origin.x, origin.y, extent.width / dx, extent.height / dy};
    result.footprint = {origin.x, origin.y, content.x + content.width + pad.x - origin.x,
                        content.y + content.height + pad.y - origin.y};
    if (!std::isfinite(result.surface.width) || !std::isfinite(result.surface.height) ||
        empty(result.footprint))
        return std::nullopt;
    return result;
}

} // namespace

CanvasOutputComposition compose_canvas_groups(const RealizedStageOutput& output,
                                              const CanvasHighlight* highlight,
                                              core::StageMaterialReadback* readback)
{
    struct Item {
        core::CanvasPlacement placement;
        QuadCommand command;
        std::size_t order;
    };
    std::map<core::StageOccurrenceId, std::vector<Item>> groups;
    std::vector<Item> screen;
    const auto& commands = output.batch.commands();
    const auto rank = [&](core::StageOccurrenceId id) {
        const auto found = output.node_order.find(id);
        return found == output.node_order.end() ? output.node_order.size() : found->second;
    };
    const auto append = [&](std::optional<core::StageOccurrenceId> group, Item item) {
        if (group)
            groups[*group].push_back(std::move(item));
        else
            screen.push_back(std::move(item));
    };
    for (std::size_t i = 0; i < commands.size(); ++i) {
        if (i >= output.geometry.sprites.size()) {
            append(std::nullopt, {{.plane = core::PresentationPlane::WorldOverlay,
                                   .painter_order = std::numeric_limits<std::int32_t>::max()},
                                  commands[i],
                                  i});
            continue;
        }
        const auto& sprite = output.geometry.sprites[i];
        const auto found = output.sprite_groups.find(sprite.node);
        const auto group =
            found == output.sprite_groups.end() ? std::nullopt : std::optional{found->second};
        append(group, {sprite.canvas, commands[i], rank(sprite.node)});
        if (highlight && highlight->sprite == i) {
            append(group, {sprite.canvas, highlight->command, rank(sprite.node)});
            for (const auto& command : highlight->additional_commands)
                append(group, {sprite.canvas, command, rank(sprite.node)});
        }
    }
    const auto sort = [](std::vector<Item>& items) {
        std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
            return std::tie(a.placement.plane, a.placement.painter_order, a.order) <
                   std::tie(b.placement.plane, b.placement.painter_order, b.order);
        });
    };
    CanvasOutputComposition result;
    // How far outside its own area each group must still draw, for itself and its ancestors.
    std::map<core::StageOccurrenceId, float> reaches;
    for (const auto& group : output.groups) {
        const auto frame = output.geometry.groups.find(group.node);
        const bool bounded = frame != output.geometry.groups.end() && frame->second.bounds;
        const auto parent = group.parent ? reaches.find(*group.parent) : reaches.end();
        reaches.emplace(
            group.node,
            bounded ? 0.0f : group.blur_radius + (parent == reaches.end() ? 0.0f : parent->second));
    }
    // Everything drawn only for a named surface counts against the effect working set.
    const auto effect = output.surface ? std::optional{StageSurfaceEffect{}} : std::nullopt;
    const bool hdr = output.geometry.color_pipeline == core::ColorPipeline::Hdr;
    const auto group_format = hdr ? RenderSurfaceFormat::Rgba16f : RenderSurfaceFormat::Rgba8;
    // Mounted nodes are parent-before-child. Reverse traversal gives a valid
    // producer-before-consumer order, including nested flatten groups.
    for (auto group = output.groups.rbegin(); group != output.groups.rend(); ++group) {
        auto& items = groups[group->node];
        const auto found = output.geometry.groups.find(group->node);
        const auto frame =
            found == output.geometry.groups.end() ? core::CanvasGroupFrame{} : found->second;
        const bool local = frame.bounds || frame.shared_bounds;
        if (items.empty() || !frame.frame_inverse)
            continue;
        sort(items);
        if (local)
            for (auto& item : items)
                stage_detail::enter_frame(item.command, *frame.frame_inverse);
        // Fit the composite mesh to the evaluated subtree, clipped to its
        // output. The leased allocation covers the viewport so finite samples
        // can change the subtree bounds without reallocating GPU resources.
        float left = std::numeric_limits<float>::infinity();
        float top = left;
        float right = -left;
        float bottom = -left;
        const auto include = [&](Vec2 point) {
            left = std::min(left, point.x);
            top = std::min(top, point.y);
            right = std::max(right, point.x);
            bottom = std::max(bottom, point.y);
        };
        for (const auto& item : items) {
            const auto& command = item.command;
            if (frame.bounds)
                break;
            // Displaced artwork must stay inside the capture at every phase, not only now.
            if (command.deformation) {
                const Rect& r = command.rect;
                const auto corners = command.affine_corners.value_or(
                    std::array{Vec2{r.x, r.y}, Vec2{r.x + r.width, r.y},
                               Vec2{r.x + r.width, r.y + r.height}, Vec2{r.x, r.y + r.height}});
                const auto& reach = command.deformation->reach;
                const auto along = [&](float Vec2::*axis) {
                    return reach.x * std::abs(corners[1].*axis - corners[0].*axis) /
                               command.deformation->artwork.width +
                           reach.y * std::abs(corners[3].*axis - corners[0].*axis) /
                               command.deformation->artwork.height;
                };
                const Vec2 pad{along(&Vec2::x), along(&Vec2::y)};
                for (const auto point : corners) {
                    include({point.x - pad.x, point.y - pad.y});
                    include({point.x + pad.x, point.y + pad.y});
                }
            } else if (command.particles) {
                // The pool can reach anywhere.
                const auto& area =
                    frame.shared_bounds ? *frame.shared_bounds : output.geometry.viewport;
                include({area.x, area.y});
                include({area.x + area.width, area.y + area.height});
            } else if (local && command.text) {
                for (const auto point :
                     stage_detail::transformed_corners(command.text->transform, command.rect))
                    include(point);
            } else if (command.affine_corners) {
                for (const auto point : *command.affine_corners)
                    include(point);
            } else {
                include({command.rect.x, command.rect.y});
                include(
                    {command.rect.x + command.rect.width, command.rect.y + command.rect.height});
            }
        }
        if (frame.bounds) {
            include({frame.bounds->x, frame.bounds->y});
            include(
                {frame.bounds->x + frame.bounds->width, frame.bounds->y + frame.bounds->height});
        }
        const auto viewport = frame.bounds          ? *frame.bounds
                              : frame.shared_bounds ? *frame.shared_bounds
                                                    : output.geometry.viewport;
        const Rect extent{left, top, right - left, bottom - top};
        const auto reach = reaches.find(group->node);
        const Rect drawn =
            intersection(extent, inflated(viewport, reach == reaches.end() ? 0.0f : reach->second));
        if (empty(drawn))
            continue;
        // Explicit bounds are used verbatim, so the mapping never depends on this frame's camera.
        const Rect bounds = frame.bounds ? *frame.bounds : drawn;
        const bool shaded =
            group->application || group->composite.color_matrix || group->composite.emission;
        const auto blur =
            group->blur_radius > 0 ? blur_layout(*group, frame, local, bounds) : std::nullopt;
        // Material and emission UVs span the sharp artwork, excluding the blur padding.
        const bool stretched =
            group->application || (group->composite.emission && group->composite.emission->mask);
        auto pass_effect = effect;
        if (group->blur_range.maximum > 0) {
            // Poses and Cameras can rescale a bounded frame at any time, so nothing proves a
            // larger filter scale for it.
            const float projection =
                local ? 0.0f : std::max(group->raster_scale.x, group->raster_scale.y);
            pass_effect = stage_blur_demand(group->surface->extent, group->blur_range, projection,
                                            shaded, group_format)
                              .effect;
        }
        if (hdr) {
            if (!pass_effect)
                pass_effect = StageSurfaceEffect{};
            pass_effect->requested_pipeline = core::ColorPipeline::Hdr;
            pass_effect->scratch_format = group_format;
            pass_effect->keep_linear = true;
        }
        QuadBatch batch;
        for (auto& item : items) {
            // The blurred surface extends past the bounds, which still cut off the content.
            if (blur && !stretched && frame.bounds)
                item.command.clip =
                    item.command.clip ? intersection(*item.command.clip, bounds) : bounds;
            batch.draw(std::move(item.command));
        }
        auto composite = group->composite;
        composite.rect = bounds;
        composite.clip = frame.clip;
        if (local) {
            const auto corners = stage_detail::transformed_corners(frame.frame, bounds);
            composite.rect = {corners[0].x, corners[0].y, bounds.width, bounds.height};
            composite.affine_corners = corners;
        }
        if (group->application) {
            for (const auto& parameter : group->application->parameters) {
                const auto* facet =
                    std::get_if<core::compiled::MaterialApplicationStandardFacetSource>(
                        &parameter.source);
                if (!facet)
                    continue;
                auto uniform = std::ranges::find_if(
                    composite.material_uniform_overrides,
                    [&](const auto& value) { return value.name == parameter.name; });
                if (uniform == composite.material_uniform_overrides.end())
                    continue;
                using Facet = core::compiled::MaterialApplicationStandardFacet;
                if (facet->facet == Facet::PaintWidth)
                    uniform->value = bounds.width;
                else if (facet->facet == Facet::PaintHeight)
                    uniform->value = bounds.height;
                else if (facet->facet == Facet::CameraZoom)
                    uniform->value = output.geometry.camera_zoom;
            }
        }
        stage_detail::apply_material_motion_samples(composite, group->motion_parameters);
        if (group->application)
            stage_detail::record_material_readback(readback, group->node, composite);
        stage_detail::apply_controller_material_parameters(composite, group->controller_parameters);
        if (blur) {
            StageBlur filter{.scale = stage_blur_scale(blur->projected),
                             .radius = {group->blur_radius * blur->density.x,
                                        group->blur_radius * blur->density.y},
                             .viewport = blur->surface};
            if (shaded) {
                // Material and grade run once, on the sharp group. The rest applies to the result.
                auto shade = composite;
                shade.rect = stretched ? bounds : blur->surface;
                shade.affine_corners.reset();
                shade.surface_source.reset();
                shade.premultiplied_texture = true;
                shade.clip.reset();
                shade.grid.reset();
                shade.deformation.reset();
                shade.visual_mask.reset();
                shade.blend_mode = stage_node_registry::default_blend_mode;
                filter.shade = std::move(shade);
                composite.material = {};
                composite.material_uniform_overrides.clear();
                composite.material_texture_overrides.clear();
                composite.color_matrix.reset();
                composite.emission.reset();
            }
            pass_effect->blur = std::move(filter);
            const auto area = blur->footprint;
            if (local) {
                const auto corners = stage_detail::transformed_corners(frame.frame, area);
                composite.rect = {corners[0].x, corners[0].y, area.width, area.height};
                composite.affine_corners = corners;
            } else
                composite.rect = area;
            composite.uv = {0, 0, area.width / blur->surface.width,
                            area.height / blur->surface.height};
            if (composite.deformation) {
                composite.deformation->artwork = {
                    (area.x - bounds.x) / bounds.width, (area.y - bounds.y) / bounds.height,
                    area.width / bounds.width, area.height / bounds.height};
            }
            if (composite.visual_mask) {
                // The mask stays on the artwork, not on the padded result.
                const auto visible = intersection(extent, viewport);
                const Rect base = frame.bounds || empty(visible) ? bounds : visible;
                for (auto* row : {&composite.visual_mask->u, &composite.visual_mask->v}) {
                    (*row)[2] += (*row)[0] * (area.x - base.x) / base.width +
                                 (*row)[1] * (area.y - base.y) / base.height;
                    (*row)[0] *= area.width / base.width;
                    (*row)[1] *= area.height / base.height;
                }
            }
        }
        result.passes.push_back({group->surface, blur && !stretched ? blur->surface : bounds,
                                 std::move(batch), std::move(pass_effect)});
        append(group->parent, {group->placement, std::move(composite), rank(group->node)});
    }
    sort(screen);
    for (auto& item : screen) {
        result.placements.push_back(item.placement);
        result.batch.draw(std::move(item.command));
    }
    if (const auto& target = output.surface ? output.surface : output.filtered_canvas_viewport) {
        auto pass_effect = output.output_effect ? output.output_effect : effect;
        if (output.geometry.color_pipeline == core::ColorPipeline::Hdr) {
            if (!pass_effect)
                pass_effect = StageSurfaceEffect{};
            pass_effect->requested_pipeline = core::ColorPipeline::Hdr;
            pass_effect->tone_mapping = output.geometry.tone_mapping;
            pass_effect->bloom = output.geometry.bloom;
            pass_effect->scratch_format = RenderSurfaceFormat::Rgba16f;
        }
        result.passes.push_back(
            {target, output.geometry.viewport, std::move(result.batch), std::move(pass_effect)});
        result.batch.clear();
        result.placements.clear();
        if (!output.surface_id) {
            QuadCommand composite;
            composite.rect = output.geometry.viewport;
            composite.surface_source = target->surface;
            composite.premultiplied_texture = true;
            composite.color = {1, 1, 1, 1};
            result.batch.draw(std::move(composite));
            result.placements.push_back({});
        }
    }
    return result;
}

} // namespace noveltea
