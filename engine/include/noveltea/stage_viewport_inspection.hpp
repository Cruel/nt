#pragma once
#ifndef NOVELTEA_STAGE_VIEWPORT_INSPECTION_HPP
#define NOVELTEA_STAGE_VIEWPORT_INSPECTION_HPP

#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT

#include <vector>

namespace noveltea {
class QuadBatch;
struct RealizedStageOutput;
struct RealizedStageFrame;
struct EditorWorldOverlayOutput;
namespace core {
struct StageSnapshot;
namespace editor {
struct StageViewportInspectionRequest;
struct StageViewportInspectionSnapshot;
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
    bool standalone_composition);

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
