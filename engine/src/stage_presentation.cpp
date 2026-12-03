#include "noveltea/stage_presentation.hpp"
#include "stage_realizers.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/render/material_parameter_value.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace noveltea {
using namespace stage_detail;
namespace {

bool same_hotspot_owner(const core::compiled::HotspotRef& left,
                        const core::compiled::HotspotRef& right)
{
    return std::visit(
        [&](const auto& lhs) {
            const auto* rhs = std::get_if<std::decay_t<decltype(lhs)>>(&right);
            if (!rhs)
                return false;
            if constexpr (requires { lhs.room; })
                return lhs.room == rhs->room;
            else
                return lhs.interactable == rhs->interactable;
        },
        left);
}

std::optional<float> coverage_alpha(const assets::TextureAsset* texture, Vec2 uv)
{
    if (!texture || !texture->alpha_coverage)
        return std::nullopt;
    return assets::sample_texture_alpha_coverage(*texture->alpha_coverage, uv.x, uv.y);
}

std::optional<core::compiled::NormalizedRect>
sample_region(const core::compiled::RectHotspotShape& shape, const StageSpriteResource* sprite)
{
    return sprite ? core::compiled::sample_hotspot_shape(shape, sprite->resource.animation_motion,
                                                         sprite->motion_phase_ms)
                  : std::optional{shape.bounds};
}

void map_sampled_transform(core::CanvasInputTarget& target, Rect bounds,
                           const std::array<Vec2, 4>& corners)
{
    if (bounds.width <= 0 || bounds.height <= 0)
        return;
    const auto inverse_world = core::inverse_affine(target.world);
    if (!inverse_world)
        return;
    auto projected = core::identity_matrix;
    projected[0] = (corners[1].x - corners[0].x) / bounds.width;
    projected[1] = (corners[1].y - corners[0].y) / bounds.width;
    projected[4] = (corners[3].x - corners[0].x) / bounds.height;
    projected[5] = (corners[3].y - corners[0].y) / bounds.height;
    projected[12] = corners[0].x - projected[0] * bounds.x - projected[4] * bounds.y;
    projected[13] = corners[0].y - projected[1] * bounds.x - projected[5] * bounds.y;
    target.view = core::multiply(projected, *inverse_world);
}

void map_region_bounds(core::InputRegion& region, core::compiled::NormalizedRect shape, Rect owner,
                       Rect uv)
{
    const auto left = std::max(static_cast<float>(shape.x), uv.x);
    const auto top = std::max(static_cast<float>(shape.y), uv.y);
    const auto source_right = static_cast<float>(shape.x + shape.width);
    const auto source_bottom = static_cast<float>(shape.y + shape.height);
    const auto right = std::min(source_right, uv.x + uv.width);
    const auto bottom = std::min(source_bottom, uv.y + uv.height);
    region.admits_input = region.admits_input && left < right && top < bottom;
    if (!region.admits_input)
        return;
    region.source_uv = {left, top, right - left, bottom - top};
    region.shape =
        Rect{owner.x + (left - uv.x) * owner.width / uv.width,
             owner.y + (top - uv.y) * owner.height / uv.height,
             (right - left) * owner.width / uv.width, (bottom - top) * owner.height / uv.height};
    region.include_max_x = right < source_right || source_right >= 1;
    region.include_max_y = bottom < source_bottom || source_bottom >= 1;
}

} // namespace

void DirectCanvasDemand::add_quads(std::size_t count) noexcept
{
    quads = count > SIZE_MAX - quads ? SIZE_MAX : quads + count;
}

void DirectCanvasDemand::add(const QuadBatch& batch, std::size_t extra)
{
    add_quads(batch.commands().size());
    add_quads(extra);
    if (!batch.empty() && std::ranges::find(batches, &batch) == batches.end())
        batches.push_back(&batch);
}

void DirectCanvasDemand::add_frame(const RealizedStageFrame& frame)
{
    for (const auto& output : frame.outputs)
        if (direct_canvas_output(output))
            add_output(frame, output,
                       !frame.highlights.empty() && output.geometry.admits_input ? 1 : 0);
}

void DirectCanvasDemand::add_output(const RealizedStageFrame& frame,
                                    const RealizedStageOutput& output, std::size_t extra)
{
    add(output.batch, extra);
    const auto entry = std::pair{&frame, &output};
    if (std::ranges::find(outputs, entry) == outputs.end())
        outputs.push_back(entry);
}

core::Result<std::shared_ptr<RealizedStageFrame>, core::Diagnostics>
StagePresentationBackend::prepare(std::shared_ptr<const core::StageSnapshot> snapshot,
                                  Size viewport, core::PresentationSnapshotRevision revision,
                                  const RealizedStageFrame* previous, bool refresh_resources,
                                  const core::RuntimePresentationSnapshot* metadata)
{
    using Result = core::Result<std::shared_ptr<RealizedStageFrame>, core::Diagnostics>;
    if (!snapshot || !std::isfinite(viewport.width) || !std::isfinite(viewport.height) ||
        viewport.width <= 0 || viewport.height <= 0)
        return failure<std::shared_ptr<RealizedStageFrame>>("stage.invalid_viewport",
                                                            "Invalid Stage snapshot or viewport");
    auto candidate = std::make_shared<RealizedStageFrame>();
    candidate->snapshot = std::move(snapshot);
    candidate->viewport = viewport;
    const Rect full_viewport{0, 0, viewport.width, viewport.height};

    for (const auto& output : candidate->snapshot->outputs) {
        const auto* destination = std::get_if<core::ViewportOutput>(&output.target);
        if (destination && !destination->visible)
            continue;
        const auto stage =
            std::ranges::find_if(candidate->snapshot->stages,
                                 [&](const auto& value) { return value.key == output.stage; });
        if (stage == candidate->snapshot->stages.end())
            return failure<std::shared_ptr<RealizedStageFrame>>("stage.missing_mount",
                                                                "Output has no mounted Stage");
        std::optional<core::WorldStageOutputFrame> world;
        core::CanvasStageOutputFrame geometry{stage->key, output.camera, full_viewport, false, {},
                                              {}};
        std::vector<std::pair<StageSpriteKey, core::Visual>> visuals;
        std::set<StageSpriteKey> panel_material_keys;
        std::vector<const core::InputRegion*> regions;
        if (stage->space == core::StageSpace::World3D) {
            auto evaluated = core::evaluate_world_output(*stage, output, full_viewport,
                                                         candidate->snapshot->desired);
            if (!evaluated)
                return Result::failure(std::move(evaluated).error());
            world = std::move(evaluated).value();
            geometry.viewport = world->viewport;
            geometry.admits_input = world->admits_input;
            auto collected = collect_world_sprites(
                *world, visuals, panel_material_keys, candidate->layout_surfaces,
                candidate->layout_surface_materials, full_viewport, revision, m_surfaces);
            if (!collected)
                return Result::failure(std::move(collected).error());
            for (const auto& target : world->regions)
                regions.push_back(&target.region);
        } else {
            auto evaluated = core::evaluate_canvas_output(*stage, output, full_viewport,
                                                          candidate->snapshot->desired);
            if (!evaluated)
                return Result::failure(std::move(evaluated).error());
            geometry = std::move(evaluated).value();
            for (const auto& draw : geometry.sprites)
                visuals.emplace_back(StageSpriteKey{draw.node, draw.attachment_index}, draw.visual);
            for (const auto& target : geometry.regions)
                regions.push_back(&target.region);
        }
        for (const auto& [key, visual] : visuals) {
            auto prepared = prepare_sprite(
                candidate->sprites, previous ? &previous->sprites : nullptr,
                previous ? &previous->dormant_motions : nullptr, key, visual, world.has_value(),
                panel_material_keys.contains(key), m_resources, refresh_resources, m_clock);
            if (!prepared)
                return Result::failure(std::move(prepared).error());
        }
        const auto validate_alpha =
            [&](const auto& targets) -> core::Result<void, core::Diagnostics> {
            for (const auto& target : targets) {
                if (!target.region.admits_input || !target.region.sample_visual_alpha)
                    continue;
                const auto sprite = std::find_if(
                    candidate->sprites.rbegin(), candidate->sprites.rend(), [&](const auto& entry) {
                        return entry.first.node == target.node && entry.second.visual.source;
                    });
                if (sprite != candidate->sprites.rend()) {
                    const auto& resource = sprite->second.resource;
                    const bool covered =
                        resource.video_stream ? resource.video_stream->has_alpha_mask()
                        : resource.animation_frames.empty()
                            ? resource.texture && resource.texture->alpha_coverage.has_value()
                            : std::ranges::all_of(resource.animation_frames, [](const auto& frame) {
                                  return frame.texture.alpha_coverage.has_value();
                              });
                    if (covered)
                        continue;
                }
                return failure<void>(
                    "presentation.visual_alpha_coverage_unavailable",
                    "Input Region requires resident coverage for its owning Visual");
            }
            return core::Result<void, core::Diagnostics>::success();
        };
        auto alpha = world ? validate_alpha(world->regions) : validate_alpha(geometry.regions);
        if (!alpha)
            return Result::failure(std::move(alpha).error());
        for (const auto* input : regions) {
            const auto& region = *input;
            // When a region follows a visual's alpha, its current animation/video
            // sample is authoritative even if lowering also named a source image.
            if (!region.alpha_mask || region.sample_visual_alpha ||
                candidate->alpha_masks.contains(*region.alpha_mask))
                continue;
            if (previous && !refresh_resources) {
                const auto old = previous->alpha_masks.find(*region.alpha_mask);
                if (old != previous->alpha_masks.end()) {
                    candidate->alpha_masks.emplace(old->first, old->second);
                    continue;
                }
            }
            auto resolved =
                m_resources.resolve(*region.alpha_mask, std::nullopt, "stage/input-mask");
            if (!resolved)
                return Result::failure(std::move(resolved).error());
            if (!resolved.value().texture || !resolved.value().texture_lease ||
                !resolved.value().texture->alpha_coverage)
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.alpha_mask_missing", "Input Region alpha mask has no resident coverage");
            candidate->alpha_masks.emplace(*region.alpha_mask, std::move(resolved).value());
        }
        RealizedStageOutput realized{std::move(geometry), {}};
        if (world) {
            auto prepared = prepare_world(realized, std::move(*world), output, m_depth_surfaces);
            if (!prepared)
                return Result::failure(std::move(prepared).error());
        } else {
            auto prepared =
                prepare_canvas(realized, *stage, output,
                               previous ? std::span<const RealizedStageOutput>{previous->outputs}
                                        : std::span<const RealizedStageOutput>{},
                               m_resources, m_surfaces);
            if (!prepared)
                return Result::failure(std::move(prepared).error());
        }
        candidate->outputs.push_back(std::move(realized));
    }
    prepare_dormant_motions(candidate->dormant_motions, candidate->sprites, *candidate->snapshot,
                            previous ? &previous->sprites : nullptr,
                            previous ? &previous->dormant_motions : nullptr);
    if (metadata && !metadata->hotspots.empty()) {
        auto prepared =
            prepare_highlights(*candidate, refresh_resources ? nullptr : previous, *metadata);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
    }
    rebuild_batches(*candidate, false);
    return Result::success(std::move(candidate));
}

core::Result<void, core::Diagnostics>
StagePresentationBackend::prepare_highlights(RealizedStageFrame& frame,
                                             const RealizedStageFrame* previous,
                                             const core::RuntimePresentationSnapshot& metadata)
{
    using Result = core::Result<void, core::Diagnostics>;
    for (const auto& output : frame.outputs) {
        if (!output.geometry.admits_input)
            continue;
        for (const auto& target : output.geometry.regions) {
            const StageHotspotSelection selection{target.node, target.region.id};
            if (frame.highlights.contains(selection))
                continue;
            const core::SpatialHitResult hit{selection.node, selection.region, {},          {},
                                             std::nullopt,   std::nullopt,     std::nullopt};
            const auto* hotspot =
                core::RoomStageProjection::semantic_hotspot(*frame.snapshot, metadata, hit);
            if (!hotspot)
                continue;
            if (const auto* shape = std::get_if<core::compiled::RectHotspotShape>(&hotspot->shape);
                shape && !shape->motion_tracks.empty())
                frame.animated_regions.try_emplace(selection, *shape);
            if (std::holds_alternative<core::compiled::NoHotspotHighlight>(hotspot->highlight) ||
                std::ranges::none_of(output.geometry.sprites, [&](const auto& draw) {
                    return draw.node == selection.node && draw.visual.source.has_value();
                }))
                continue;
            if (previous) {
                const auto old = previous->highlights.find(selection);
                if (old != previous->highlights.end() && old->second.definition == *hotspot) {
                    frame.highlights.emplace(selection, old->second);
                    continue;
                }
            }
            std::vector<core::PresentationHotspot> owner_hotspots;
            for (const auto& candidate : metadata.hotspots)
                if (same_hotspot_owner(hotspot->ref, candidate.ref))
                    owner_hotspots.push_back(candidate);
            auto resources =
                m_resources.resolve_hotspot(*hotspot, owner_hotspots, selection.region.text());
            if (!resources)
                return Result::failure(std::move(resources).error());
            frame.highlights.emplace(
                selection,
                RealizedStageFrame::HotspotHighlight{
                    *hotspot, std::move(resources).value(),
                    m_clock ? std::optional{m_clock->gameplay_time} : std::nullopt,
                    m_clock ? std::optional{m_clock->unscaled_presentation_time} : std::nullopt});
        }
    }
    return Result::success();
}

void StagePresentationBackend::rebuild_batches(RealizedStageFrame& frame, bool sample_media)
{
    for (auto& output : frame.outputs) {
        output.batch.clear();
        output.input_transforms_sampled = false;
        if (output.world)
            rebuild_world(output, frame.sprites, frame.layout_surfaces,
                          frame.layout_surface_materials, m_clock);
        else
            rebuild_canvas(output, frame.sprites, frame.viewport, m_clock, m_diagnostics,
                           sample_media);
    }
}

core::Result<bool, core::Diagnostics>
StagePresentationBackend::reconcile(std::shared_ptr<const core::StageSnapshot> snapshot,
                                    core::PresentationSnapshotRevision revision, Size viewport,
                                    const Admission& admit)
{
    return reconcile(std::move(snapshot), revision, viewport, admit, nullptr);
}

core::Result<bool, core::Diagnostics>
StagePresentationBackend::reconcile(std::shared_ptr<const core::StageSnapshot> snapshot,
                                    core::PresentationSnapshotRevision revision, Size viewport,
                                    const Admission& admit,
                                    const core::RuntimePresentationSnapshot* metadata)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const auto* previous = frame();
    const auto* previous_metadata = m_revision ? this->snapshot(*m_revision) : nullptr;
    const bool hotspots_changed =
        metadata && !metadata->hotspots.empty()
            ? !previous_metadata || previous_metadata->hotspots != metadata->hotspots ||
                  previous_metadata->mode != metadata->mode ||
                  previous_metadata->current_room != metadata->current_room
            : previous && (!previous->highlights.empty() || !previous->animated_regions.empty());
    const bool has_surfaces =
        previous && std::ranges::any_of(previous->outputs, [](const auto& output) {
            return output.world || output.surface || !output.groups.empty();
        });
    // A predecessor and a destination may be sampled differently in the same
    // transition frame. They cannot alias writable surface generations.
    const bool unchanged = previous && snapshot && !m_resources_dirty && !hotspots_changed &&
                           previous->viewport == viewport &&
                           (!has_surfaces || m_revision == revision) &&
                           (previous->snapshot == snapshot || *previous->snapshot == *snapshot);
    std::shared_ptr<RealizedStageFrame> candidate;
    if (unchanged) {
        const auto current = m_frames.find(*m_revision);
        candidate = current->second;
    } else {
        auto prepared =
            prepare(std::move(snapshot), viewport, revision, previous, m_resources_dirty, metadata);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
        candidate = std::move(prepared).value();
    }
    if (admit) {
        auto admitted = admit(*candidate);
        if (!admitted)
            return Result::failure(std::move(admitted).error());
    }
    const bool changed = !unchanged || m_revision != revision;
    std::vector<std::shared_ptr<RealizedStageFrame>> retired;
    if (const auto old = m_frames.find(revision);
        old != m_frames.end() && old->second != candidate) {
        ++m_retained_structure_rebuilds;
        retired.push_back(old->second);
    }
    m_frames.insert_or_assign(revision, std::move(candidate));
    m_revision = revision;
    m_resources_dirty = false;
    if (changed) {
        m_input_sample.clear();
        m_input_sample_resources.reset();
        if (m_generation != std::numeric_limits<std::uint64_t>::max())
            ++m_generation;
    }
    retire_unreferenced_streams(retired);
    return Result::success(changed);
}

const RealizedStageFrame* StagePresentationBackend::frame() const noexcept
{
    return m_revision ? frame(*m_revision) : nullptr;
}

core::Result<RealizedStageFrame, core::Diagnostics>
StagePresentationBackend::sample_disposable(const core::StageTransformSamples& transforms,
                                            const core::StageViewOverrides& views)
{
    const auto* committed = frame();
    if (!committed)
        return failure<RealizedStageFrame>("stage.preview_sample_missing",
                                           "No committed Stage frame to sample");
    return sample_disposable(*committed, transforms, views);
}

core::Result<RealizedStageFrame, core::Diagnostics>
StagePresentationBackend::sample_disposable(const RealizedStageFrame& source,
                                            const core::StageTransformSamples& transforms,
                                            const core::StageViewOverrides& views)
{
    using Result = core::Result<RealizedStageFrame, core::Diagnostics>;
    if (!source.snapshot)
        return failure<RealizedStageFrame>("stage.preview_sample_missing",
                                           "No Stage snapshot to sample");
    auto sampled = source;
    const Rect viewport{0, 0, sampled.viewport.width, sampled.viewport.height};
    for (auto& output : sampled.outputs) {
        const auto& snapshot = *sampled.snapshot;
        const auto stage = std::ranges::find_if(
            snapshot.stages, [&](const auto& item) { return item.key == output.geometry.stage; });
        const auto definition = std::ranges::find_if(snapshot.outputs, [&](const auto& item) {
            if (item.stage != output.geometry.stage || item.camera != output.geometry.camera)
                return false;
            if (output.surface_id)
                return item.target == std::variant<core::ViewportOutput, core::RenderSurfaceId>{
                                          *output.surface_id};
            const auto* target = std::get_if<core::ViewportOutput>(&item.target);
            return target && target->visible &&
                   output.geometry.viewport == Rect{target->bounds.x * viewport.width,
                                                    target->bounds.y * viewport.height,
                                                    target->bounds.width * viewport.width,
                                                    target->bounds.height * viewport.height};
        });
        if (stage == snapshot.stages.end() || definition == snapshot.outputs.end())
            return failure<RealizedStageFrame>("stage.preview_sample_missing",
                                               "Committed output definition is missing");
        // Workspace views affect viewport outputs only. Authored offscreen
        // RenderSurface camera producers retain their own projection.
        const auto view = views.find(output.geometry.camera);
        const auto* override_view =
            !output.surface && view != views.end() ? &view->second : nullptr;
        const Rect target = output.surface ? output.geometry.viewport : viewport;
        if (output.world) {
            auto geometry = core::evaluate_world_output(
                *stage, *definition, target, snapshot.desired, {}, transforms, override_view);
            if (!geometry)
                return Result::failure(std::move(geometry).error());
            output.world->geometry = std::move(geometry).value();
            std::get<WorldMeshBatch>(output.world->pass.content).camera =
                output.world->geometry.matrices;
        } else {
            auto geometry = core::evaluate_canvas_output(
                *stage, *definition, target, snapshot.desired, {}, transforms, override_view);
            if (!geometry)
                return Result::failure(std::move(geometry).error());
            output.geometry = std::move(geometry).value();
        }
    }
    rebuild_batches(sampled, false);
    return Result::success(std::move(sampled));
}

core::Result<void, core::Diagnostics> StagePresentationBackend::apply_focused_transform_snapshot(
    std::shared_ptr<const core::StageSnapshot> snapshot)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!m_focused_replacement || !m_revision || !snapshot || m_resources_dirty)
        return failure<void>("stage.preview_transform_unavailable",
                             "No compatible committed focused Stage");
    const auto current = m_frames.find(*m_revision);
    const auto metadata = m_snapshots.find(*m_revision);
    if (current == m_frames.end() || metadata == m_snapshots.end())
        return failure<void>("stage.preview_transform_unavailable",
                             "No committed focused Stage snapshot");
    auto source = *current->second;
    source.snapshot = std::move(snapshot);
    source.direct_replay.reset();
    source.direct_input_sample.reset();
    auto sampled = sample_disposable(source, {}, {});
    if (!sampled)
        return Result::failure(std::move(sampled).error());
    metadata->second.stages = source.snapshot;
    current->second = std::make_shared<RealizedStageFrame>(std::move(sampled).value());
    m_input_sample.clear();
    m_input_sample_resources.reset();
    return Result::success();
}

core::Result<void, core::Diagnostics> StagePresentationBackend::sample_track(
    core::PresentationSnapshotRevision revision, StageSpriteKey key, std::string_view id,
    std::uint64_t elapsed_ms, const core::CanvasSpriteDraw& draw, QuadCommand& command)
{
    const auto frame = m_frames.find(revision);
    if (frame == m_frames.end())
        return failure<void>("stage.track_revision_missing",
                             "Sprite track revision is unavailable");
    return sample_sprite_track(frame->second->sprites, key, id, elapsed_ms, draw, command);
}

core::Result<bool, core::Diagnostics>
StagePresentationBackend::reconcile(const core::RuntimePresentationSnapshot& snapshot,
                                    Size viewport, const Admission& admit)
{
    auto result = reconcile(snapshot.stages, snapshot.revision, viewport, admit, &snapshot);
    if (result)
        m_snapshots.insert_or_assign(snapshot.revision, snapshot);
    return result;
}

const core::RuntimePresentationSnapshot*
StagePresentationBackend::snapshot(core::PresentationSnapshotRevision revision) const noexcept
{
    const auto found = m_snapshots.find(revision);
    return found == m_snapshots.end() ? nullptr : &found->second;
}

core::Result<std::unique_ptr<StagePresentationBackend>, core::Diagnostics>
StagePresentationBackend::prepare_replacement(SpriteResourceResolver& resources,
                                              const core::RuntimePresentationSnapshot& snapshot,
                                              Size viewport, const Admission& admit,
                                              std::optional<std::uint64_t> sample_time_ms)
{
    using Result = core::Result<std::unique_ptr<StagePresentationBackend>, core::Diagnostics>;
    auto candidate =
        std::make_unique<StagePresentationBackend>(resources, m_surfaces, m_depth_surfaces);
    candidate->m_clock = sample_time_ms ? std::optional{core::RuntimeClockUpdate{}}
                                        : (m_fixed_sample ? std::nullopt : m_clock);
    auto prepared =
        candidate->prepare(snapshot.stages, viewport, snapshot.revision,
                           sample_time_ms || m_fixed_sample ? nullptr : frame(), true, &snapshot);
    if (!prepared)
        return Result::failure(std::move(prepared).error());
    candidate->m_frames.emplace(snapshot.revision, std::move(prepared).value());
    candidate->m_snapshots.emplace(snapshot.revision, snapshot);
    candidate->m_revision = snapshot.revision;
    if (sample_time_ms) {
        // The candidate seed already contains the requested media sample.
        // Establish deterministic epochs without seeking to time zero first.
        auto& frame = *candidate->m_frames.find(snapshot.revision)->second;
        seed_fixed_sprite_epochs(frame.sprites);
        for (auto& output : frame.outputs)
            for (auto& group : output.groups)
                group.started_at = std::chrono::microseconds{0};
        for (auto& [_, highlight] : frame.highlights)
            highlight.gameplay_start = highlight.unscaled_start = std::chrono::microseconds{0};
        core::RuntimeClockUpdate clock;
        clock.gameplay_time = clock.unscaled_presentation_time =
            std::chrono::milliseconds(*sample_time_ms);
        candidate->realize(clock);
        if (!fixed_sprite_sample_ready(frame.sprites, *sample_time_ms))
            return failure<std::unique_ptr<StagePresentationBackend>>(
                "stage.preview_sample_unready", "Fixed Stage video sample is not ready.");
        auto diagnostics = candidate->take_diagnostics();
        if (!diagnostics.empty())
            return Result::failure(std::move(diagnostics));
        candidate->m_fixed_sample = true;
    }
    if (admit) {
        auto admitted = admit(*candidate->frame());
        if (!admitted)
            return Result::failure(std::move(admitted).error());
    }
    return Result::success(std::move(candidate));
}

void StagePresentationBackend::adopt_replacement(StagePresentationBackend& prepared)
{
    const auto predecessor = m_revision;
    const auto revision = *prepared.m_revision;
    m_frames.merge(prepared.m_frames);
    m_snapshots.merge(prepared.m_snapshots);
    m_revision = revision;
    m_fixed_sample = prepared.m_fixed_sample;
    m_focused_replacement = true;
    m_clock = prepared.m_clock;
    m_resources_dirty = false;
    m_input_sample.clear();
    m_input_sample_resources.reset();
    if (m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
    ++m_retained_structure_rebuilds;
    const std::array retained{predecessor.value_or(revision), revision};
    retain_only(retained);
}

const RealizedStageFrame*
StagePresentationBackend::frame(core::PresentationSnapshotRevision revision) const noexcept
{
    const auto found = m_frames.find(revision);
    return found == m_frames.end() ? nullptr : found->second.get();
}

core::Result<bool, core::Diagnostics> StagePresentationBackend::resize(Size viewport,
                                                                       bool raster_changed,
                                                                       const Admission& admit,
                                                                       bool current_only)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const bool needs_surfaces =
        raster_changed && std::ranges::any_of(m_frames, [](const auto& entry) {
            return std::ranges::any_of(entry.second->outputs, [](const auto& output) {
                return output.world || output.surface || !output.groups.empty();
            });
        });
    if (!frame() || (frame()->viewport == viewport && !needs_surfaces))
        return Result::success(false);
    std::map<core::PresentationSnapshotRevision, std::shared_ptr<RealizedStageFrame>> candidates;
    std::map<const RealizedStageFrame*, std::shared_ptr<RealizedStageFrame>> prepared;
    for (const auto& [revision, previous] : m_frames) {
        if (current_only && revision != m_revision) {
            candidates.emplace(revision, previous);
            continue;
        }
        const auto found = prepared.find(previous.get());
        if (found != prepared.end()) {
            candidates.emplace(revision, found->second);
            continue;
        }
        auto candidate = prepare(previous->snapshot, viewport, revision, previous.get(), false,
                                 snapshot(revision));
        if (!candidate)
            return Result::failure(std::move(candidate).error());
        if (admit) {
            auto admitted = admit(*candidate.value());
            if (!admitted)
                return Result::failure(std::move(admitted).error());
        }
        prepared.emplace(previous.get(), candidate.value());
        candidates.emplace(revision, std::move(candidate).value());
    }
    m_frames.swap(candidates);
    m_input_sample.clear();
    m_input_sample_resources.reset();
    if (m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
    return Result::success(true);
}

bool StagePresentationBackend::restore_revision(
    core::PresentationSnapshotRevision revision) noexcept
{
    if (!m_frames.contains(revision))
        return false;
    if (m_revision != revision) {
        if (m_generation != std::numeric_limits<std::uint64_t>::max())
            ++m_generation;
        m_input_sample.clear();
        m_input_sample_resources.reset();
    }
    m_revision = revision;
    return true;
}

void StagePresentationBackend::retire_unreferenced_streams(
    const std::vector<std::shared_ptr<RealizedStageFrame>>& retired)
{
    std::set<SpriteVideoStream*> live;
    const auto visit = [](const RealizedStageFrame& frame, const auto& callback) {
        for (const auto& [_, sprite] : frame.sprites) {
            if (sprite.resource.video_stream)
                callback(sprite.resource.video_stream.get());
            for (const auto& track : sprite.tracks)
                for (const auto& pose : track.frames)
                    if (pose.replacement && pose.replacement->video_stream)
                        callback(pose.replacement->video_stream.get());
        }
    };
    for (const auto& [_, frame] : m_frames)
        visit(*frame, [&](auto* stream) { live.insert(stream); });
    for (const auto& frame : retired)
        visit(*frame, [&](auto* stream) {
            if (live.insert(stream).second)
                stream->suspend();
        });
}

void StagePresentationBackend::retain_only(
    std::span<const core::PresentationSnapshotRevision> revisions)
{
    std::vector<std::shared_ptr<RealizedStageFrame>> retired;
    for (auto it = m_frames.begin(); it != m_frames.end();) {
        if (it->first == m_revision || std::ranges::find(revisions, it->first) != revisions.end()) {
            ++it;
            continue;
        }
        retired.push_back(std::move(it->second));
        m_snapshots.erase(it->first);
        it = m_frames.erase(it);
    }
    retire_unreferenced_streams(retired);
}

void StagePresentationBackend::reset() noexcept
{
    std::vector<std::shared_ptr<RealizedStageFrame>> retired;
    for (auto& [_, frame] : m_frames)
        retired.push_back(std::move(frame));
    m_frames.clear();
    m_snapshots.clear();
    m_input_sample.clear();
    m_input_sample_resources.reset();
    retire_unreferenced_streams(retired);
    m_revision.reset();
    m_clock.reset();
    m_fixed_sample = false;
    m_focused_replacement = false;
    m_diagnostics.clear();
    m_resources_dirty = false;
    if (m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
}

void StagePresentationBackend::realize(const core::RuntimeClockUpdate& clock)
{
    if (m_fixed_sample)
        return;
    m_clock = clock;
    // Aliased revisions of an unchanged Stage share one realized frame.
    std::set<RealizedStageFrame*> visited;
    SpriteClockSample sprite_sample;
    for (auto& [revision, frame] : m_frames) {
        if (m_focused_replacement && revision != m_revision)
            continue;
        if (!visited.insert(frame.get()).second)
            continue;
        for (auto& [_, epoch] : frame->dormant_motions)
            if (!epoch.started_at)
                epoch.started_at = clock_time(clock, epoch.clock);
        for (auto& [key, highlight] : frame->highlights) {
            if (!highlight.gameplay_start)
                highlight.gameplay_start = clock.gameplay_time;
            if (!highlight.unscaled_start)
                highlight.unscaled_start = clock.unscaled_presentation_time;
        }
        for (auto& output : frame->outputs)
            sample_canvas_groups(output, clock);
        const bool changed = sprite_sample.advance(frame->sprites, clock, m_diagnostics);
        if (changed) {
            rebuild_batches(*frame);
            ++m_clock_batch_rebuilds;
        }
    }
}

core::Result<StageMotionPosition, StageMotionControlError>
StagePresentationBackend::motion_position(StageSpriteKey key,
                                          const core::RuntimeClockUpdate& clock) const
{
    using Result = core::Result<StageMotionPosition, StageMotionControlError>;
    const auto* current = frame();
    if (!current)
        return Result::failure(StageMotionControlError::MissingOccurrence);
    const auto found = current->sprites.find(key);
    if (found == current->sprites.end())
        return Result::failure(StageMotionControlError::MissingOccurrence);
    return sprite_motion_position(found->second, clock);
}

core::Result<bool, StageMotionControlError>
StagePresentationBackend::control_motion(StageSpriteKey key, const StageMotionControl& control,
                                         const core::RuntimeClockUpdate& clock)
{
    using Result = core::Result<bool, StageMotionControlError>;
    const auto position = motion_position(key, clock);
    if (!position)
        return Result::failure(position.error());
    if (m_fixed_sample)
        return Result::failure(StageMotionControlError::Unsupported);
    const auto& current = frame()->sprites.find(key)->second;
    const auto anchor = sprite_motion_anchor(current, position.value(), control, clock);
    if (!anchor)
        return Result::failure(anchor.error());
    // Retained compatible revisions share occurrence playback, including
    // decoder ownership. Updating them together prevents a stale revision
    // from resampling a shared decoder at a different phase.
    for (auto& [_, retained] : m_frames) {
        const auto found = retained->sprites.find(key);
        if (found != retained->sprites.end())
            apply_sprite_motion_anchor(found->second, current, anchor.value());
    }
    realize(clock);
    return Result::success(true);
}

std::optional<CanvasHighlight>
StagePresentationBackend::highlight(core::PresentationSnapshotRevision revision,
                                    const RealizedStageOutput& output,
                                    const StageHotspotSelection& selection, bool pressed) const
{
    const auto* source = frame(revision);
    if (!source)
        return std::nullopt;
    return highlight(*source, output, selection, pressed);
}

std::optional<CanvasHighlight>
StagePresentationBackend::highlight(const RealizedStageFrame& source_frame,
                                    const RealizedStageOutput& output,
                                    const StageHotspotSelection& selection, bool pressed) const
{
    const auto* source = &source_frame;
    if (!output.geometry.admits_input)
        return std::nullopt;
    const auto highlight = source->highlights.find(selection);
    if (highlight == source->highlights.end())
        return std::nullopt;
    const auto& commands = output.batch.commands();
    auto index = std::min(commands.size(), output.geometry.sprites.size());
    while (index > 0) {
        --index;
        if (output.geometry.sprites[index].node != selection.node ||
            !commands[index].texture.valid())
            continue;
        const auto& [definition, resources, gameplay_start, unscaled_start] = highlight->second;
        auto command = commands[index];
        command.material = resources.material;
        command.material_texture_overrides.clear();
        for (const auto& texture : definition.material_texture_overrides)
            command.material_texture_overrides.push_back({texture.name, texture.source});
        command.material_uniform_overrides.clear();
        for (const auto& parameter : definition.material_parameters) {
            std::optional<ShaderUniformValue> value;
            if (parameter.value) {
                value = render_material_parameter_value(*parameter.value);
            } else if (parameter.standard_facet) {
                float scalar = 0;
                switch (*parameter.standard_facet) {
                case core::MaterialStandardFacet::OccurrenceTime:
                    if (m_clock) {
                        const bool unscaled =
                            parameter.clock == core::MaterialClockPolicy::UnscaledPresentation;
                        scalar = std::chrono::duration<float>(
                                     elapsed_since(unscaled ? m_clock->unscaled_presentation_time
                                                            : m_clock->gameplay_time,
                                                   unscaled ? unscaled_start : gameplay_start))
                                     .count();
                    }
                    break;
                case core::MaterialStandardFacet::PaintWidth:
                    scalar = command.rect.width;
                    break;
                case core::MaterialStandardFacet::PaintHeight:
                    scalar = command.rect.height;
                    break;
                case core::MaterialStandardFacet::ViewportWidth:
                    scalar = output.geometry.viewport.width;
                    break;
                case core::MaterialStandardFacet::ViewportHeight:
                    scalar = output.geometry.viewport.height;
                    break;
                case core::MaterialStandardFacet::CameraZoom:
                    scalar = output.geometry.camera_zoom;
                    break;
                }
                value = ShaderUniformValue{scalar};
            }
            if (value)
                command.material_uniform_overrides.push_back({parameter.name, *value});
        }
        command.hotspot_bounds = {0, 0, 1, 1};
        if (const auto* rect = std::get_if<core::compiled::RectHotspotShape>(&definition.shape)) {
            const auto& draw = output.geometry.sprites[index];
            const StageSpriteKey key{draw.node, draw.attachment_index};
            const auto sprite = source->sprites.find(key);
            const auto motion = output.motion_samples.find(key);
            const auto bounds =
                motion == output.motion_samples.end()
                    ? sample_region(*rect,
                                    sprite != source->sprites.end() ? &sprite->second : nullptr)
                    : core::compiled::sample_hotspot_shape(*rect, motion->second.motion,
                                                           motion->second.phase_ms);
            if (!bounds)
                return std::nullopt;
            command.hotspot_bounds = {static_cast<float>(bounds->x), static_cast<float>(bounds->y),
                                      static_cast<float>(bounds->width),
                                      static_cast<float>(bounds->height)};
        }
        command.hotspot_image_dimensions = {static_cast<float>(definition.source_width),
                                            static_cast<float>(definition.source_height)};
        if (resources.mask) {
            command.hotspot_mask = Texture{resources.mask->handle};
            command.hotspot_mask_dimensions = {static_cast<float>(resources.mask->width),
                                               static_cast<float>(resources.mask->height)};
        }
        command.hotspot_hovered = !pressed;
        command.hotspot_pressed = pressed;
        return CanvasHighlight{index, std::move(command)};
    }
    return std::nullopt;
}

core::Result<QuadBatch, core::Diagnostics>
StagePresentationBackend::direct_canvas_binding_samples(const DirectCanvasDemand& demand) const
{
    using Result = core::Result<QuadBatch, core::Diagnostics>;
    QuadBatch samples;
    for (const auto& [frame, output] : demand.outputs) {
        const auto& commands = output->batch.commands();
        for (std::size_t i = 0; i < std::min(commands.size(), output->geometry.sprites.size());
             ++i) {
            const auto& draw = output->geometry.sprites[i];
            const auto found = frame->sprites.find({draw.node, draw.attachment_index});
            if (found == frame->sprites.end() || found->second.tracks.empty())
                continue;
            auto sampled = append_sprite_binding_samples(samples, found->second, draw, commands[i]);
            if (!sampled)
                return Result::failure(std::move(sampled).error());
        }
        for (const auto& [selection, _] : frame->highlights)
            if (auto selected = highlight(*frame, *output, selection, false))
                samples.draw(std::move(selected->command));
    }
    return Result::success(std::move(samples));
}

void StagePresentationBackend::set_input_sample(std::vector<RealizedStageOutput> outputs,
                                                std::shared_ptr<const RealizedStageFrame> resources)
{
    m_input_sample = std::move(outputs);
    m_input_sample_resources = std::move(resources);
    m_input_sample_generation = m_generation;
}

std::span<const RealizedStageOutput> StagePresentationBackend::input_outputs() const noexcept
{
    if (!m_input_sample.empty() && m_input_sample_generation == m_generation)
        return m_input_sample;
    if (const auto* current = frame())
        return current->direct_input_sample ? current->direct_input_sample->outputs
                                            : current->outputs;
    return {};
}

std::optional<core::SpatialHitResult>
StagePresentationBackend::pick(Vec2 point, core::LayoutInputMode screen_ui,
                               bool screen_consumed) const
{
    const auto* live = frame();
    const auto* current = m_input_sample_generation == m_generation && m_input_sample_resources
                              ? m_input_sample_resources.get()
                          : live && live->direct_input_sample ? live->direct_input_sample.get()
                                                              : live;
    if (!current || screen_ui == core::LayoutInputMode::BlockGameplay ||
        screen_ui == core::LayoutInputMode::Modal ||
        (screen_ui == core::LayoutInputMode::Normal && screen_consumed))
        return std::nullopt;
    const auto outputs = input_outputs();
    for (auto it = outputs.rbegin(); it != outputs.rend(); ++it) {
        if (!it->geometry.admits_input || !it->geometry.viewport.contains(point))
            continue;
        const auto mask_alpha = [&](const core::InputRegion& region,
                                    Vec2 uv) -> std::optional<float> {
            if (region.alpha_mask) {
                const auto mask = current->alpha_masks.find(*region.alpha_mask);
                if (mask != current->alpha_masks.end() && mask->second.texture_lease)
                    return coverage_alpha(&mask->second.texture_lease->asset(), uv);
            }
            return std::nullopt;
        };
        if (it->world) {
            const auto& world = it->world->geometry;
            return core::pick_world_output(
                world, point, [&](auto node, const auto& region, Vec2 uv) -> std::optional<float> {
                    if (!region.sample_visual_alpha)
                        return mask_alpha(region, uv);
                    for (auto draw = world.draws.rbegin(); draw != world.draws.rend(); ++draw) {
                        if (draw->node != node)
                            continue;
                        const auto found = current->sprites.find({node, draw->attachment_index});
                        if (found == current->sprites.end())
                            continue;
                        const auto& sprite = found->second;
                        if (const auto& video = sprite.resource.video_stream;
                            video && video->has_alpha_mask())
                            return video->alpha_at(uv.x, uv.y);
                        if (sprite.visual.source)
                            return coverage_alpha(displayed_texture(sprite), uv);
                    }
                    return std::nullopt;
                });
        }
        const auto& geometry = it->geometry;
        std::optional<core::CanvasStageOutputFrame> animated_geometry;
        if (!current->animated_regions.empty() || it->input_transforms_sampled) {
            animated_geometry.emplace(geometry.stage, geometry.camera, geometry.viewport,
                                      geometry.admits_input, std::vector<core::CanvasSpriteDraw>{},
                                      geometry.regions, geometry.camera_zoom);
            for (auto& target : animated_geometry->regions) {
                const auto shape = current->animated_regions.find({target.node, target.region.id});
                if (shape == current->animated_regions.end() && !it->input_transforms_sampled)
                    continue;
                const auto draw = std::ranges::find_if(
                    geometry.sprites.rbegin(), geometry.sprites.rend(), [&](const auto& sprite) {
                        return sprite.node == target.node && sprite.visual.source;
                    });
                if (draw == geometry.sprites.rend())
                    continue;
                const auto index =
                    static_cast<std::size_t>(draw.base() - geometry.sprites.begin() - 1);
                if (it->input_transforms_sampled && index < it->batch.commands().size()) {
                    const auto& command = it->batch.commands()[index];
                    if (command.affine_corners)
                        map_sampled_transform(target, draw->visual.bounds, *command.affine_corners);
                }
                if (shape == current->animated_regions.end())
                    continue;
                const StageSpriteKey key{draw->node, draw->attachment_index};
                const auto sprite = current->sprites.find(key);
                const auto motion = it->motion_samples.find(key);
                const auto bounds =
                    motion == it->motion_samples.end()
                        ? sample_region(shape->second, sprite == current->sprites.end()
                                                           ? nullptr
                                                           : &sprite->second)
                        : core::compiled::sample_hotspot_shape(shape->second, motion->second.motion,
                                                               motion->second.phase_ms);
                if (bounds)
                    map_region_bounds(target.region, *bounds, draw->visual.bounds,
                                      draw->visual.source_uv);
                else
                    target.region.admits_input = false;
            }
        }
        return core::pick_canvas_output(
            animated_geometry ? *animated_geometry : geometry, point,
            [&](auto node, const auto& region, Vec2 uv) -> std::optional<float> {
                if (region.sample_visual_alpha) {
                    // The frontmost raster Visual on the node supplies the sample.
                    for (auto draw = it->geometry.sprites.rbegin();
                         draw != it->geometry.sprites.rend(); ++draw) {
                        if (draw->node != node || !draw->visual.source)
                            continue;
                        const auto index = static_cast<std::size_t>(
                            draw.base() - it->geometry.sprites.begin() - 1);
                        if (index < it->batch.commands().size()) {
                            const auto& command = it->batch.commands()[index];
                            if (command.video_alpha_mask) {
                                const auto page = current->replay_video_alpha.find(
                                    command.video_alpha_mask->handle);
                                if (page != current->replay_video_alpha.end())
                                    return page->second->alpha_at(uv.x, uv.y);
                            }
                        }
                        const StageSpriteKey key{node, draw->attachment_index};
                        const auto motion = it->motion_samples.find(key);
                        if (motion != it->motion_samples.end()) {
                            const auto& sample = motion->second;
                            if (sample.stream && sample.stream->has_alpha_mask())
                                return sample.stream->alpha_at(uv.x, uv.y);
                            if (sample.texture)
                                return coverage_alpha(&sample.texture->asset(), uv);
                        }
                        const auto sprite = current->sprites.find(key);
                        if (sprite == current->sprites.end())
                            continue;
                        if (const auto& video = sprite->second.resource.video_stream;
                            video && video->has_alpha_mask())
                            return video->alpha_at(uv.x, uv.y);
                        return coverage_alpha(displayed_texture(sprite->second), uv);
                    }
                    return std::nullopt;
                }
                return mask_alpha(region, uv);
            });
    }
    return std::nullopt;
}

} // namespace noveltea
