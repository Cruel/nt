#include "stage_realizers.hpp"

namespace noveltea::stage_detail {

core::Result<void, core::Diagnostics>
prepare_layout_surface(SurfacePasses& panels, SurfacePasses& materials, const core::WorldDraw& draw,
                       Rect viewport, core::PresentationSnapshotRevision revision,
                       const SurfaceAllocator& surfaces, const SurfacePasses& kept_panels)
{
    using Result = core::Result<void, core::Diagnostics>;
    (void)viewport;
    if (draw.layout_surface && !panels.contains(draw.node)) {
        if (!core::valid_layout_surface_size(draw.layout_surface->width,
                                             draw.layout_surface->height))
            return failure<void>("spatial.invalid_layout_surface_size",
                                 "LayoutSurface requires integral positive width and height "
                                 "within 8192 per axis and 16777216 pixels.");
        if (!surfaces)
            return failure<void>("stage.surface_allocator_unavailable",
                                 "LayoutSurface requires a color surface allocator");
        const RenderSurfaceExtent extent{static_cast<std::uint16_t>(draw.layout_surface->width),
                                         static_cast<std::uint16_t>(draw.layout_surface->height)};
        const Rect panel_viewport{0, 0, static_cast<float>(extent.width),
                                  static_cast<float>(extent.height)};
        LayoutSurfaceBatch batch{revision, draw.node, draw.layout_surface->layout, extent};
        RenderSurfaceLease target;
        if (const auto kept = kept_panels.find(draw.node); kept != kept_panels.end()) {
            const auto& kept_batch = std::get<LayoutSurfaceBatch>(kept->second.content);
            if (kept_batch.layout == batch.layout && kept_batch.extent == batch.extent) {
                target = kept->second.target;
                batch.document_revision = kept_batch.document_revision;
            }
        }
        if (!target) {
            auto surface = surfaces(panel_viewport);
            if (!surface)
                return Result::failure(std::move(surface).error());
            if (!surface.value())
                return failure<void>("stage.surface_allocator_invalid",
                                     "LayoutSurface allocator returned an empty lease");
            target = std::move(surface).value();
        }
        if (target->extent != extent)
            return failure<void>("stage.layout_surface_extent_mismatch",
                                 "LayoutSurface allocator returned an unexpected surface extent");
        panels.emplace(draw.node,
                       StageSurfacePass{std::move(target), panel_viewport, std::move(batch)});
        if (draw.layout_surface->material) {
            auto material_target = surfaces(panel_viewport);
            if (!material_target)
                return Result::failure(std::move(material_target).error());
            if (!material_target.value())
                return failure<void>("stage.surface_allocator_invalid",
                                     "LayoutSurface Material allocator returned an empty lease");
            if (material_target.value()->extent != extent)
                return failure<void>(
                    "stage.layout_surface_extent_mismatch",
                    "LayoutSurface Material allocator returned an unexpected surface extent");
            materials.emplace(draw.node,
                              StageSurfacePass{std::move(material_target).value(), panel_viewport,
                                               LayoutSurfaceMaterialBatch{}});
        }
    }
    return Result::success();
}
void bind_layout_surface(WorldMeshCommand& command, const core::WorldDraw& draw,
                         const StageSpriteResource& sprite, const SurfacePasses& panels,
                         SurfacePasses& materials, const Clock& clock,
                         const StageMotionNodeSamples* motion,
                         core::StageMaterialReadback* readback)
{
    if (draw.layout_surface) {
        const auto panel = panels.find(draw.node);
        if (panel != panels.end()) {
            command.surface_source = panel->second.target->surface;
            const auto material = materials.find(draw.node);
            if (material != materials.end() && sprite.visual.material && sprite.resource.material) {
                QuadCommand paint;
                paint.rect = material->second.viewport;
                paint.surface_source = panel->second.target->surface;
                paint.material = *sprite.resource.material;
                paint.color = sprite.resource.tint;
                paint.material_texture_overrides = sprite.texture_bindings;
                bind_sprite_material(paint, sprite.visual, sprite, paint.rect, 1, clock, false);
                {
                    const std::array<Vec2, 4> corners{
                        Vec2{paint.rect.x, paint.rect.y},
                        Vec2{paint.rect.x + paint.rect.width, paint.rect.y},
                        Vec2{paint.rect.x + paint.rect.width, paint.rect.y + paint.rect.height},
                        Vec2{paint.rect.x, paint.rect.y + paint.rect.height}};
                    apply_motion_node_visual_samples(paint, draw.node, sprite.visual, corners,
                                                     Size{paint.rect.width, paint.rect.height},
                                                     motion, readback);
                }
                auto& batch = std::get<LayoutSurfaceMaterialBatch>(material->second.content).batch;
                batch.clear();
                batch.draw(std::move(paint));
                command.surface_source = material->second.target->surface;
                command.color = Color{};
            }
        }
    }
}

} // namespace noveltea::stage_detail
