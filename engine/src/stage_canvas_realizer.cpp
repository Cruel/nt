#include "stage_realizers.hpp"
#include "noveltea/render/material_parameter_value.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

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
    if (!command.affine_corners) {
        command.affine_corners = transformed_corners(inverse, command.rect);
        return;
    }
    for (auto& corner : *command.affine_corners) {
        const auto p = core::transform_point(inverse, {corner.x, corner.y, 0});
        corner = {p.x, p.y};
    }
}

// A bounded group keeps its whole rectangle on the surface, even the part outside the viewport.
// Grow the allocation toward one texel per pixel, within twice the viewport on each axis.
static Rect group_surface_area(const core::CanvasStageOutputFrame& geometry,
                               core::StageOccurrenceId node)
{
    auto area = geometry.viewport;
    const auto found = geometry.groups.find(node);
    if (found == geometry.groups.end() || !found->second.bounds)
        return area;
    const auto corners = transformed_corners(found->second.frame, *found->second.bounds);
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
        // The Engine2D request keeps stored bytes: both are linear data, never sRGB color.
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
        if (const auto* mask = core::stage_visual_mask(node.attachments))
            if (auto result =
                    prepare(node, mask->image, "stage/mask/", output.visual_masks,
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

DeformationDraw canvas_deformation(const RealizedStageOutput& output, core::StageOccurrenceId node,
                                   const core::Deformation& deformation, Vec2 size,
                                   const StageMotionNodeSamples* motion)
{
    double seconds = 0;
    if (motion)
        if (const auto found = motion->deformation_seconds.find(node);
            found != motion->deformation_seconds.end())
            seconds = found->second;
    const auto sample = core::sample_deformation(deformation, size, seconds);
    DeformationDraw draw{.offset = sample.offset, .reach = sample.reach, .lever = sample.lever};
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
    if (const auto found = output.visual_masks.find(node);
        found != output.visual_masks.end() && found->second.texture) {
        draw.texture = Texture{found->second.texture->handle};
        if (found->second.texture_lease)
            found->second.texture_lease->mark_used_on_owner();
    }
    return draw;
}

VisualMaskDraw canvas_visual_mask(const RealizedStageOutput& output, core::StageOccurrenceId node,
                                  const core::VisualMask& mask, Rect bounds, Rect fit)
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
    return visual_mask_draw(output, node, mask, rows);
}

VisualMaskDraw world_visual_mask(const RealizedStageOutput& output, core::StageOccurrenceId node,
                                 const core::VisualMask& mask, const core::WorldPrimitive& shape)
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

core::Result<void, core::Diagnostics> prepare_canvas(RealizedStageOutput& realized,
                                                     const core::MountedStage& stage,
                                                     const core::StageOutputSnapshot& output,
                                                     std::span<const RealizedStageOutput> previous,
                                                     SpriteResourceResolver& resources,
                                                     const SurfaceAllocator& surfaces)
{
    using Result = core::Result<void, core::Diagnostics>;
    // A flattened group is a painter-order atom. All descendants are
    // captured by their nearest flattened ancestor, even when their own
    // plane or painter order would otherwise interleave with other nodes.
    std::map<core::StageOccurrenceId, bool> visible;
    std::set<core::StageOccurrenceId> controlled;
    std::map<core::StageOccurrenceId, std::optional<core::StageOccurrenceId>> containing;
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
            auto surface = surfaces(group_surface_area(realized.geometry, node.occurrence));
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
            if (const auto* mask = core::stage_visual_mask(node.attachments))
                composite.visual_mask =
                    canvas_visual_mask(realized, node.occurrence, *mask,
                                       node.flatten_bounds.value_or(realized.geometry.viewport));
            if (node.grid_mesh)
                composite.grid = GridSize{node.grid_mesh->columns, node.grid_mesh->rows};
            RealizedStageOutput::Group entry{
                node.occurrence,      group, node.canvas, std::move(surface).value(),
                std::move(composite), {},    {}};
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
    if (const auto* target = std::get_if<core::SurfaceOutput>(&output.target)) {
        if (!surfaces)
            return failure<void>("stage.surface_allocator_unavailable",
                                 "Camera output requires a color surface allocator");
        auto surface = surfaces(realized.geometry.viewport);
        if (!surface)
            return Result::failure(std::move(surface).error());
        if (!surface.value())
            return failure<void>("stage.surface_allocator_invalid",
                                 "Camera output allocator returned an empty lease");
        realized.surface_id = target->surface;
        realized.surface = std::move(surface).value();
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

void rebuild_canvas(RealizedStageOutput& output, Sprites& sprites, const StageTexts& texts,
                    Size viewport, const Clock& clock, core::Diagnostics& diagnostics,
                    bool sample_media, const StageMotionNodeSamples* motion,
                    core::StageMaterialReadback* readback)
{
    for (auto& group : output.groups) {
        if (group.deformation)
            group.composite.deformation = canvas_deformation(output, group.node, *group.deformation,
                                                             group.deformation_size, motion);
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
        const auto found = sprites.find({draw.node, draw.attachment_index});
        if (found == sprites.end())
            continue;
        auto& sprite = found->second;
        if (sprite.awaiting_initial_fixed_video_sample)
            continue;
        auto command = canvas_sprite(draw, sprite, output.geometry, viewport, clock, diagnostics,
                                     sample_media, motion, readback);
        bind_stage_surface(command, draw.visual.surface, output);
        if (draw.visual_mask)
            command.visual_mask =
                canvas_visual_mask(output, draw.node, *draw.visual_mask, draw.visual.bounds,
                                   sprite.resource.video_content_rect.value_or(Rect{0, 0, 1, 1}));
        if (draw.deformation) {
            const auto fit = sprite.resource.video_content_rect.value_or(Rect{0, 0, 1, 1});
            command.deformation = canvas_deformation(
                output, draw.node, *draw.deformation,
                {draw.visual.bounds.width * fit.width, draw.visual.bounds.height * fit.height},
                motion);
        }
        output.input_transforms_sampled |= output.geometry.admits_input && command.affine_corners &&
                                           *command.affine_corners != draw.corners;
        output.batch.draw(std::move(command));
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
    // Everything drawn only for a named surface counts against the effect working set.
    const auto effect = output.surface ? std::optional{StageSurfaceEffect{}} : std::nullopt;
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
                    return reach.x * std::abs(corners[1].*axis - corners[0].*axis) +
                           reach.y * std::abs(corners[3].*axis - corners[0].*axis);
                };
                const Vec2 pad{along(&Vec2::x), along(&Vec2::y)};
                for (const auto point : corners) {
                    include({point.x - pad.x, point.y - pad.y});
                    include({point.x + pad.x, point.y + pad.y});
                }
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
        left = std::max(left, viewport.x);
        top = std::max(top, viewport.y);
        right = std::min(right, viewport.x + viewport.width);
        bottom = std::min(bottom, viewport.y + viewport.height);
        if (right <= left || bottom <= top)
            continue;
        // Explicit bounds are used verbatim, so the mapping never depends on this frame's camera.
        const Rect bounds =
            frame.bounds ? *frame.bounds : Rect{left, top, right - left, bottom - top};
        QuadBatch batch;
        for (auto& item : items)
            batch.draw(std::move(item.command));
        result.passes.push_back({group->surface, bounds, std::move(batch), effect});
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
        append(group->parent, {group->placement, std::move(composite), rank(group->node)});
    }
    sort(screen);
    for (auto& item : screen) {
        result.placements.push_back(item.placement);
        result.batch.draw(std::move(item.command));
    }
    if (output.surface) {
        result.passes.push_back(
            {output.surface, output.geometry.viewport, std::move(result.batch), effect});
        result.batch.clear();
        result.placements.clear();
    }
    return result;
}

} // namespace noveltea
