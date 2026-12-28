#pragma once
#ifndef NOVELTEA_STAGE_VIEWPORT_INSPECTION_HPP
#define NOVELTEA_STAGE_VIEWPORT_INSPECTION_HPP

#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT

#include "noveltea/math/geometry.hpp"
#include "noveltea/render/render_surface.hpp"

#include <functional>
#include <optional>
#include <vector>

namespace noveltea {
class QuadBatch;
struct RealizedStageOutput;
struct RealizedStageFrame;
struct EditorWorldOverlayOutput;
struct StageSurfacePass;
struct StageOutputCost;
struct HdrCapabilityDiagnostics;
struct StageDrawPlan;
namespace core {
struct StageSnapshot;
struct StageAcousticFrame;
struct MountedStageNode;
namespace editor {
struct StageViewportInspectionRequest;
struct StageViewportInspectionSnapshot;
struct StageOutputInspectionTarget;
struct StageOutputInspectionReport;
} // namespace editor
} // namespace core

namespace editor_inspection {

void apply_focused_stage_inspection(std::vector<RealizedStageOutput>& outputs,
                                    const core::StageSnapshot& snapshot,
                                    const core::editor::StageViewportInspectionRequest& request,
                                    bool standalone_composition);

[[nodiscard]] core::editor::StageViewportInspectionSnapshot
build_stage_viewport_inspection_snapshot(
    const RealizedStageFrame& frame, const core::editor::StageViewportInspectionRequest& request,
    bool standalone_composition, const HdrCapabilityDiagnostics& capability,
    const core::StageAcousticFrame* audition = nullptr,
    const std::function<std::string_view(const core::MountedStageNode&, bool)>& audio_state = {});

// Null when the previewed Stage has no such output.
[[nodiscard]] const RealizedStageOutput*
find_inspected_output(const RealizedStageFrame& frame, std::uint32_t authored_index) noexcept;

// The pass that draws the output's own image. Empty for one drawn straight into the game picture.
[[nodiscard]] std::optional<StageSurfacePass> stage_output_pass(const RealizedStageOutput& output);

// `cost` covers the pass above. `direct_scale` is game picture pixels per reference unit.
[[nodiscard]] core::editor::StageOutputInspectionReport describe_stage_output(
    const RealizedStageFrame& frame, const core::editor::StageOutputInspectionTarget& target,
    const std::function<StageOutputCost(const StageSurfacePass&)>& cost, Vec2 direct_scale);

// Turns a copy of the output's pass into one that publishes the inspected image.
void set_inspected_image(StageSurfacePass& pass,
                         const core::editor::StageOutputInspectionTarget& target);

// Shows only `image`, on black, in place of the whole Stage picture. Camera feeds and masks
// already sampled the public images, so only the final composition changes.
void isolate_inspected_output(StageDrawPlan& plan, const RealizedStageFrame& frame,
                              const RealizedStageOutput& output, const RenderSurfaceLease& image);

void append_inspection_canvas_overlays(QuadBatch& overlay, const RealizedStageFrame& frame,
                                       const core::editor::StageViewportInspectionRequest& request,
                                       bool standalone_composition, float stroke_width = 1.5f);

void append_inspection_world_overlays(std::vector<EditorWorldOverlayOutput>& world_outputs,
                                      const RealizedStageFrame& frame,
                                      const core::editor::StageViewportInspectionRequest& request,
                                      bool standalone_composition);

} // namespace editor_inspection
} // namespace noveltea

#endif

#endif // NOVELTEA_STAGE_VIEWPORT_INSPECTION_HPP
