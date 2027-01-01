#pragma once

#include "noveltea/renderer.hpp"
#include "noveltea/active_text_layout.hpp"
#include "noveltea/stage_presentation.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace noveltea {

struct StageDrawOutput {
    Rect viewport;
    QuadBatch world;
    QuadBatch underlay;
    bool direct = false;
    DirectCanvasBatchLease prepared_world = nullptr;
    RetainedDirectCanvasBatchLease retained_world = nullptr;
    DirectCanvasBatchLease prepared_underlay = nullptr;
    RetainedDirectCanvasBatchLease retained_underlay = nullptr;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    std::optional<RenderSurface> editor_world_surface = std::nullopt;
    std::size_t frame_output_index = 0;
#endif
};
struct StageOverlayDraw {
    std::int32_t order = 0;
    QuadBatch batch;
    bool direct = false;
    DirectCanvasBatchLease prepared = nullptr;
    RetainedDirectCanvasBatchLease retained = nullptr;
};
struct StageDrawPlan {
    std::vector<StageSurfacePass> surfaces;
    std::vector<StageDrawOutput> outputs;
    std::vector<StageOverlayDraw> overlays;
    std::shared_ptr<RealizedStageFrame> input_frame = nullptr;
    std::vector<std::shared_ptr<const RealizedStageFrame>> resource_frames = {};
    bool has_direct = false;
    // A screen Canvas draws images from this plan's surfaces, such as feeds and flattened groups.
    bool composes_canvas = false;
    bool media_pinned = false;
};

struct StageDirectReplay {
    StageDrawPlan plan;
};
using StageHighlightSampler =
    std::function<std::optional<CanvasHighlight>(const RealizedStageOutput&)>;

[[nodiscard]] inline StageDrawPlan
make_stage_draw_plan(std::span<const RealizedStageOutput> outputs, Size reference,
                     const StageHighlightSampler& highlight_for = {},
                     const std::optional<core::StageMountKey>& hidden_stage = std::nullopt)
{
    StageDrawPlan plan;
    const auto screen_outputs = std::ranges::count_if(outputs, [&](const auto& output) {
        return !output.surface && !(hidden_stage && output.geometry.stage == *hidden_stage);
    });
    const bool native_overlay = screen_outputs == 1;
    for (std::size_t output_index = 0; output_index < outputs.size(); ++output_index) {
        const auto& output = outputs[output_index];
        if (hidden_stage && output.geometry.stage == *hidden_stage)
            continue;
        const auto viewport = output.geometry.viewport;
        const bool use_native_overlay =
            native_overlay && viewport == Rect{0, 0, reference.width, reference.height};
        StageDrawOutput draw{viewport, {}, {}, direct_canvas_output(output)};
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
        draw.frame_output_index = output_index;
#endif
        plan.has_direct |= draw.direct;
        if (output.world) {
            plan.surfaces.push_back(output.world->pass);
            if (const auto highlight = highlight_for ? highlight_for(output) : std::nullopt) {
                auto& commands = std::get<WorldMeshBatch>(plan.surfaces.back().content).commands;
                if (highlight->sprite < commands.size()) {
                    auto overlay = commands[highlight->sprite];
                    overlay.transparent = true;
                    overlay.blend_mode = stage_node_registry::default_blend_mode;
                    overlay.color_matrix.reset();
                    overlay.visual_mask.reset();
                    // The highlight marks the region that takes input.
                    overlay.deformation.reset();
                    overlay.hotspot_overlay = highlight->command;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                    overlay.editor_occurrence.reset();
#endif
                    const auto first = highlight->sprite + 1;
                    commands.insert(commands.begin() + first, overlay);
                    std::size_t offset = 1;
                    for (const auto& command : highlight->additional_commands) {
                        overlay.hotspot_overlay = command;
                        commands.insert(commands.begin() + first + offset++, overlay);
                    }
                }
            }
            if (!output.surface) {
                plan.outputs.push_back({viewport, output.batch, {}});
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                plan.outputs.back().editor_world_surface = output.world->pass.target->surface;
                plan.outputs.back().frame_output_index = output_index;
#endif
            }
            continue;
        }
        std::optional<CanvasOutputComposition> composed;
        const auto highlight = highlight_for ? highlight_for(output) : std::nullopt;
        if (!output.groups.empty() || output.surface || output.filtered_canvas_viewport ||
            highlight) {
            composed = compose_canvas_groups(output, highlight ? &*highlight : nullptr);
            for (auto& surface : composed->passes)
                plan.surfaces.push_back(std::move(surface));
        }
        if (output.surface)
            continue;
        const auto& commands = composed ? composed->batch.commands() : output.batch.commands();
        for (std::size_t index = 0; index < commands.size(); ++index) {
            const auto placement =
                composed ? composed->placements[index]
                : index < output.geometry.sprites.size()
                    ? output.geometry.sprites[index].canvas
                    : core::CanvasPlacement{.plane = core::PresentationPlane::WorldOverlay,
                                            .painter_order =
                                                std::numeric_limits<std::int32_t>::max()};
            if (placement.plane == core::PresentationPlane::GameUi) {
                draw.underlay.draw(commands[index]);
                continue;
            }
            if (use_native_overlay && placement.plane == core::PresentationPlane::WorldOverlay) {
                const auto found = std::lower_bound(
                    plan.overlays.begin(), plan.overlays.end(), placement.painter_order,
                    [](const auto& entry, auto order) { return entry.order < order; });
                if (found != plan.overlays.end() && found->order == placement.painter_order)
                    found->batch.draw(commands[index]);
                else {
                    StageOverlayDraw overlay;
                    overlay.order = placement.painter_order;
                    overlay.direct = draw.direct;
                    overlay.batch.draw(commands[index]);
                    plan.overlays.insert(found, std::move(overlay));
                }
            } else {
                draw.world.draw(commands[index]);
            }
        }
        plan.composes_canvas |= !draw.direct;
        plan.outputs.push_back(std::move(draw));
    }
    return plan;
}

// Transition endpoints may show one panel document through one surface, which has a
// single producer per frame. The later pass wins: callers add the source before the target.
inline void append_stage_pass(std::vector<StageSurfacePass>& passes, StageSurfacePass pass)
{
    if (std::holds_alternative<LayoutSurfaceBatch>(pass.content)) {
        const auto found = std::ranges::find(passes, pass.target, &StageSurfacePass::target);
        if (found != passes.end()) {
            *found = std::move(pass);
            return;
        }
    }
    passes.push_back(std::move(pass));
}

inline void prepend_stage_panels(StageDrawPlan& plan, const RealizedStageFrame& frame,
                                 std::span<const RealizedStageOutput> samples = {})
{
    std::vector<StageSurfacePass> panels;
    for (const auto& [_, panel] : frame.layout_surfaces)
        panels.push_back(panel);
    for (const auto& [occurrence, material] : frame.layout_surface_materials) {
        const StageSurfacePass* paint = &material;
        for (const auto& output : samples) {
            if (!output.world)
                continue;
            const auto found = output.world->layout_material_samples.find(occurrence);
            if (found != output.world->layout_material_samples.end()) {
                paint = &found->second;
                break;
            }
        }
        panels.push_back(*paint);
    }
    panels.insert(panels.end(), std::make_move_iterator(plan.surfaces.begin()),
                  std::make_move_iterator(plan.surfaces.end()));
    plan.surfaces = std::move(panels);
}

// Preserve exact resource leases without retaining an earlier replay chain.
[[nodiscard]] inline std::shared_ptr<RealizedStageFrame>
snapshot_stage_draw_resources(const RealizedStageFrame& frame,
                              std::span<const RealizedStageOutput> outputs)
{
    auto sample = std::make_shared<RealizedStageFrame>(frame);
    sample->direct_replay.reset();
    sample->direct_input_sample.reset();
    sample->complete_sample.reset();
    sample->replay_video_pages.clear();
    sample->replay_video_alpha.clear();
    sample->outputs.assign(outputs.begin(), outputs.end());
    return sample;
}

template<class Visitor> void visit_direct_batches(StageDrawPlan& plan, Visitor&& visit)
{
    for (auto& output : plan.outputs)
        if (output.direct) {
            if (!output.world.empty())
                visit(output.world, output.retained_world, output.prepared_world);
            if (!output.underlay.empty())
                visit(output.underlay, output.retained_underlay, output.prepared_underlay);
        }
    for (auto& overlay : plan.overlays)
        if (overlay.direct && !overlay.batch.empty())
            visit(overlay.batch, overlay.retained, overlay.prepared);
}

[[nodiscard]] inline std::size_t stage_direct_quad_count(const StageDrawPlan& plan)
{
    std::size_t count = 0;
    for (const auto& output : plan.outputs)
        if (output.direct)
            count += output.world.commands().size() + output.underlay.commands().size();
    for (const auto& overlay : plan.overlays)
        if (overlay.direct)
            count += overlay.batch.commands().size();
    return count;
}

[[nodiscard]] inline std::size_t stage_direct_replay_count(const RealizedStageFrame* frame)
{
    return frame && frame->direct_replay ? stage_direct_quad_count(frame->direct_replay->plan) : 0;
}

[[nodiscard]] inline std::vector<GridSize>
stage_direct_replay_grids(const RealizedStageFrame* frame)
{
    std::vector<GridSize> grids;
    if (!frame || !frame->direct_replay)
        return grids;
    const auto collect = [&](const QuadBatch& batch) {
        for (const auto& command : batch.commands())
            if (command.grid)
                grids.push_back(*command.grid);
    };
    const auto& plan = frame->direct_replay->plan;
    for (const auto& output : plan.outputs) {
        collect(output.world);
        collect(output.underlay);
    }
    for (const auto& overlay : plan.overlays)
        collect(overlay.batch);
    return grids;
}

[[nodiscard]] inline std::size_t stage_direct_replay_text_count(const RealizedStageFrame* frame)
{
    if (!frame || !frame->direct_replay)
        return 0;
    const auto& plan = frame->direct_replay->plan;
    DirectCanvasDemand demand;
    const auto count = [&](const QuadBatch& batch) {
        for (const auto& command : batch.commands())
            if (command.text && command.text->layout) {
                const auto glyphs = command.text->layout->glyphs.size();
                demand.add_text_quads(glyphs > SIZE_MAX / 4 ? SIZE_MAX : 4 * glyphs);
            }
    };
    for (const auto& output : plan.outputs)
        if (output.direct) {
            count(output.world);
            count(output.underlay);
        }
    for (const auto& overlay : plan.overlays)
        if (overlay.direct)
            count(overlay.batch);
    return demand.text_quads;
}

inline void include_stage_replay_demand(DirectCanvasDemand& demand)
{
    std::set<const RealizedStageFrame*> seen;
    for (const auto& [frame, output] : demand.outputs) {
        if (!frame || !seen.insert(frame).second)
            continue;
        DirectCanvasDemand base;
        base.add_frame(*frame);
        const auto replay = stage_direct_replay_count(frame);
        if (replay > base.quads)
            demand.add_quads(replay - base.quads);
        auto grids = base.grids;
        cover_grids(grids, stage_direct_replay_grids(frame));
        demand.grids.insert(demand.grids.end(),
                            grids.begin() + static_cast<std::ptrdiff_t>(base.grids.size()),
                            grids.end());
        const auto replay_text = stage_direct_replay_text_count(frame);
        if (replay_text > base.text_quads)
            demand.add_text_quads(replay_text - base.text_quads);
    }
}

// A video texture lease pins the allocation, not its mutable decoder page.
// Pin the exact color and alpha pages referenced by this complete sample.
// The fixed-size decoder rings hold instead of overwriting a replay page.
[[nodiscard]] inline core::Result<void, core::Diagnostics>
pin_stage_direct_media(StageDrawPlan& plan)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (plan.media_pinned || !plan.input_frame)
        return Result::success();
    std::set<std::uint16_t> colors, masks;
    visit_direct_batches(plan, [&](const auto& batch, auto&, auto&) {
        for (const auto& command : batch.commands()) {
            if (command.texture.valid())
                colors.insert(command.texture.handle);
            if (command.video_alpha_mask)
                masks.insert(command.video_alpha_mask->handle);
        }
    });
    auto& snapshot = *plan.input_frame;
    std::set<std::uint16_t> pinned_colors;
    bool failed = false;
    const auto texture = [&](const std::optional<assets::AssetLease<assets::TextureAsset>>& lease) {
        if (!lease || !lease->asset().video_session || !colors.contains(lease->asset().handle) ||
            !pinned_colors.insert(lease->asset().handle).second)
            return;
        auto page =
            lease->asset().video_session->retain_replay_page_on_owner(lease->asset().handle);
        if (!page) {
            failed = true;
            return;
        }
        snapshot.replay_video_pages.push_back(std::move(page));
    };
    const auto stream = [&](const std::shared_ptr<SpriteVideoStream>& video) {
        if (!video || !video->has_alpha_mask())
            return;
        const auto mask = video->alpha_mask();
        if (!mask || !masks.contains(mask->handle) ||
            snapshot.replay_video_alpha.contains(mask->handle))
            return;
        auto page = video->retain_alpha_sample();
        if (!page || page->texture().handle != mask->handle) {
            failed = true;
            return;
        }
        snapshot.replay_video_alpha.emplace(mask->handle, std::move(page));
    };
    const auto visual = [&](const PreparedSpriteVisual& resource) {
        texture(resource.texture_lease);
        for (const auto& animation : resource.animation_frames)
            texture(animation.texture_lease);
        stream(resource.video_stream);
    };
    const auto frame = [&](const RealizedStageFrame& owner) {
        for (const auto& [_, sprite] : owner.sprites) {
            texture(sprite.displayed_lease);
            visual(sprite.resource);
            for (const auto& track : sprite.tracks)
                for (const auto& pose : track.frames) {
                    texture(pose.sampled_lease);
                    if (pose.replacement)
                        visual(*pose.replacement);
                }
        }
        for (const auto& output : owner.outputs)
            for (const auto& [_, sample] : output.motion_samples) {
                texture(sample.texture);
                stream(sample.stream);
            }
    };
    frame(snapshot);
    for (const auto& owner : plan.resource_frames)
        frame(*owner);
    if (failed || snapshot.replay_video_alpha.size() != masks.size())
        return Result::failure({{.code = "stage.canvas_media_replay_unavailable",
                                 .message = "Direct Canvas video sample cannot be retained"}});
    plan.media_pinned = true;
    return Result::success();
}

[[nodiscard]] inline core::Result<void, core::Diagnostics>
retain_stage_draw_plan(Renderer& renderer, StageDrawPlan& plan)
{
    using Result = core::Result<void, core::Diagnostics>;
    std::vector<const QuadBatch*> batches;
    std::vector<RetainedDirectCanvasBatchLease*> destinations;
    visit_direct_batches(plan, [&](const auto& batch, auto& retained, auto&) {
        if (!retained) {
            batches.push_back(&batch);
            destinations.push_back(&retained);
        }
    });
    if (batches.empty())
        return pin_stage_direct_media(plan);
    auto captured = renderer.retain_direct_canvas(batches);
    if (!captured)
        return Result::failure(std::move(captured).error());
    for (std::size_t i = 0; i < destinations.size(); ++i)
        *destinations[i] = std::move(captured.value()[i]);
    return pin_stage_direct_media(plan);
}

[[nodiscard]] inline core::Result<void, core::Diagnostics>
prepare_stage_direct_plans(Renderer& renderer, StageDrawPlan& target,
                           StageDrawPlan* source = nullptr)
{
    using Result = core::Result<void, core::Diagnostics>;
    std::vector<RetainedDirectCanvasBatchLease> packets;
    std::vector<DirectCanvasBatchLease*> destinations;
    for (auto* plan : {source, &target}) {
        if (!plan)
            continue;
        auto captured = retain_stage_draw_plan(renderer, *plan);
        if (!captured)
            return captured;
        visit_direct_batches(*plan, [&](const auto&, auto& retained, auto& prepared) {
            packets.push_back(retained);
            destinations.push_back(&prepared);
        });
    }
    if (packets.empty())
        return Result::success();
    auto prepared = renderer.prepare_direct_canvas(packets);
    if (!prepared)
        return Result::failure(std::move(prepared).error());
    for (std::size_t i = 0; i < destinations.size(); ++i)
        *destinations[i] = std::move(prepared.value()[i]);
    return Result::success();
}

// The cache contains CPU geometry/bindings and exact resource owners. Never
// retain transient allocations past the bgfx frame boundary.
[[nodiscard]] inline std::shared_ptr<const StageDirectReplay>
retain_stage_sample(const StageDrawPlan& plan)
{
    auto replay = std::make_shared<StageDirectReplay>(StageDirectReplay{plan});
    visit_direct_batches(replay->plan,
                         [](const auto&, auto&, auto& prepared) { prepared.reset(); });
    return replay;
}

[[nodiscard]] inline std::shared_ptr<const StageDirectReplay>
retain_stage_replay(const StageDrawPlan& plan)
{
    return plan.has_direct ? retain_stage_sample(plan) : nullptr;
}

// World outputs only copy their surface to a fixed viewport, so they need no matching draw plan.
[[nodiscard]] inline bool samples_match_surfaces(const StageDrawPlan& plan) noexcept
{
    return !plan.surfaces.empty() && (plan.has_direct || plan.composes_canvas);
}

inline void install_complete_stage_sample(const RealizedStageFrame& frame,
                                          const StageDrawPlan& plan)
{
    frame.complete_sample = samples_match_surfaces(plan) ? retain_stage_sample(plan) : nullptr;
}

// Admission draws the surfaces from `outputs` before the first live frame.
inline void seed_complete_stage_sample(const RealizedStageFrame& frame,
                                       std::span<const RealizedStageOutput> outputs)
{
    if (frame.complete_sample)
        return;
    auto plan = make_stage_draw_plan(outputs, frame.viewport);
    if (!samples_match_surfaces(plan))
        return;
    plan.input_frame = snapshot_stage_draw_resources(frame, outputs);
    install_complete_stage_sample(frame, plan);
}

inline void install_stage_replay(const RealizedStageFrame& frame,
                                 std::shared_ptr<const StageDirectReplay> replay)
{
    frame.direct_input_sample = replay ? replay->plan.input_frame : nullptr;
    frame.direct_replay = std::move(replay);
}

[[nodiscard]] inline core::Result<std::shared_ptr<const StageDirectReplay>, core::Diagnostics>
capture_admitted_stage_replay(Renderer& renderer, const RealizedStageFrame& frame)
{
    using Result = core::Result<std::shared_ptr<const StageDirectReplay>, core::Diagnostics>;
    auto plan = make_stage_draw_plan(frame.outputs, frame.viewport);
    if (!plan.has_direct)
        return Result::success(std::shared_ptr<const StageDirectReplay>{});
    prepend_stage_panels(plan, frame);
    plan.input_frame = snapshot_stage_draw_resources(frame, frame.outputs);
    auto captured = retain_stage_draw_plan(renderer, plan);
    if (!captured)
        return Result::failure(std::move(captured).error());
    return Result::success(retain_stage_replay(plan));
}

// Used by the live renderer and regression tests. Neither endpoint submits
// before complete preparation; on failure both endpoints replay known-good
// packets without consulting the live Material catalog.
[[nodiscard]] inline core::Result<bool, core::Diagnostics> prepare_stage_direct_or_replay(
    Renderer& renderer, StageDrawPlan& target, const RealizedStageFrame* target_frame,
    StageDrawPlan* source, const RealizedStageFrame* source_frame, core::Diagnostics& diagnostics)
{
    using Result = core::Result<bool, core::Diagnostics>;
    auto prepared = prepare_stage_direct_plans(renderer, target, source);
    if (prepared)
        return Result::success(false);
    core::append_diagnostics(diagnostics, std::move(prepared).error());
    if ((target.has_direct && (!target_frame || !target_frame->direct_replay)) ||
        (source && source->has_direct && (!source_frame || !source_frame->direct_replay)))
        return Result::failure({{.code = "stage.canvas_replay_unavailable",
                                 .message = "No admitted direct Canvas sample to replay"}});
    if (target_frame && target_frame->direct_replay)
        target = target_frame->direct_replay->plan;
    if (source && source_frame && source_frame->direct_replay)
        *source = source_frame->direct_replay->plan;
    prepared = prepare_stage_direct_plans(renderer, target, source);
    if (!prepared)
        return Result::failure(std::move(prepared).error());
    return Result::success(true);
}

// The surfaces kept their last complete images. Draw the Canvas around them from that same
// sample, never from the one that failed. `mark` precedes this frame's direct preparation.
[[nodiscard]] inline core::Result<void, core::Diagnostics>
restore_complete_stage_sample(Renderer& renderer, const DirectCanvasMark& mark,
                              StageDrawPlan& target, const RealizedStageFrame* target_frame,
                              StageDrawPlan* source, const RealizedStageFrame* source_frame)
{
    using Result = core::Result<void, core::Diagnostics>;
    const std::array endpoints{std::pair{&target, target_frame}, std::pair{source, source_frame}};
    for (const auto& [plan, frame] : endpoints)
        if (plan && samples_match_surfaces(*plan) && (!frame || !frame->complete_sample))
            return Result::failure({{.code = "stage.complete_sample_unavailable",
                                     .message = "No complete Stage sample matches the images"}});
    for (const auto& [plan, frame] : endpoints)
        if (plan && samples_match_surfaces(*plan))
            *plan = frame->complete_sample->plan;
    renderer.rewind_direct_canvas(mark);
    return prepare_stage_direct_plans(renderer, target, source);
}

} // namespace noveltea
