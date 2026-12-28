#pragma once

#include <bgfx/bgfx.h>
#include "noveltea/render/stage_surface_pass.hpp"

namespace noveltea::bgfx_backend {

// Native media conversions run before consumers. This is a per-frame GPU work budget,
// not an occurrence count: held videos use no conversion view.
inline constexpr bgfx::ViewId native_video_view_capacity = 104;
// Simulation substeps run after native video, whose images they may sample, and before every
// Stage producer that samples their result.
inline constexpr bgfx::ViewId simulation_view_begin = native_video_view_capacity;
inline constexpr bgfx::ViewId simulation_view_capacity = 64;
inline constexpr bgfx::ViewId shadow_producer_begin =
    simulation_view_begin + simulation_view_capacity;
inline constexpr bgfx::ViewId shadow_producer_capacity = 16;
inline constexpr bgfx::ViewId layout_surface_view_begin =
    shadow_producer_begin + shadow_producer_capacity;
inline constexpr bgfx::ViewId layout_surface_view_end =
    layout_surface_view_begin +
    layout_surface_producer_capacity * layout_surface_views_per_producer - 1;
// Retained immutable samples are declared here, before every Stage producer, and use no
// Stage view of their own.
inline constexpr bgfx::ViewId stage_retained_sample_view = layout_surface_view_end;
// Stage producers share these views as consecutive intervals of varying length.
inline constexpr bgfx::ViewId stage_view_capacity = 96;
inline constexpr bgfx::ViewId stage_producer_begin = layout_surface_view_end + 1;
inline constexpr bgfx::ViewId presentation_view_base = stage_producer_begin + stage_view_capacity;
inline constexpr bgfx::ViewId render_view_capacity = 1024;
// Keep geometry producers before all screen composition consumers and after
// shadow and LayoutSurface producers, independently of the leased pool size.
inline constexpr bgfx::ViewId stage_producer_capacity = 24;
// Private on-demand intermediates per Stage producer, beyond scratch and promotion.
inline constexpr std::uint16_t stage_producer_intermediate_capacity = 6;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
inline constexpr bgfx::ViewId editor_gizmo_view_count = 3;
#else
inline constexpr bgfx::ViewId editor_gizmo_view_count = 0;
#endif
static_assert(presentation_view_base + 255 + editor_gizmo_view_count < render_view_capacity);
static_assert(shadow_producer_begin == 168 && layout_surface_view_begin == 184);
static_assert(stage_retained_sample_view == 663 && stage_producer_begin == 664);
static_assert(presentation_view_base == 760);
[[nodiscard]] constexpr bgfx::ViewId layout_surface_first_view(std::uint16_t slot) noexcept
{
    return layout_surface_view_begin + slot * layout_surface_views_per_producer;
}
[[nodiscard]] constexpr bgfx::ViewId layout_surface_last_view(std::uint16_t slot) noexcept
{
    return layout_surface_first_view(slot) + layout_surface_views_per_producer - 1;
}

// World postprocess resolves before GameUi; full-game postprocess precedes debug chrome.
enum ViewId : bgfx::ViewId {
    ViewPresentationClear = presentation_view_base,
    ViewPostprocessSceneClear = presentation_view_base + 1,
    ViewWorldSourceBackground = presentation_view_base + 2,
    ViewWorldSourceContent = presentation_view_base + 3,
    ViewWorldSourceSceneComposite = presentation_view_base + 4,
    ViewWorldSourceOverlayBegin = presentation_view_base + 5,
    ViewWorldSourceOverlayEnd = presentation_view_base + 28,
    ViewWorldTargetBackground = presentation_view_base + 29,
    ViewWorldTargetContent = presentation_view_base + 30,
    ViewWorldTargetSceneComposite = presentation_view_base + 31,
    ViewWorldOrdinaryComposite = ViewWorldTargetSceneComposite,
    ViewWorldNativeOverlay = presentation_view_base + 32,
    ViewWorldTargetOverlayBegin = presentation_view_base + 33,
    ViewWorldTargetOverlayEnd = presentation_view_base + 56,
    ViewWorldTransitionSourceComposite = presentation_view_base + 57,
    ViewWorldTransitionTargetComposite = presentation_view_base + 58,
    ViewGameTransition = presentation_view_base + 59,
    ViewWorldPostprocessBegin = presentation_view_base + 60,
    ViewWorldPostprocessEnd = presentation_view_base + 63,
    ViewWorldPostprocessComposite = ViewWorldPostprocessBegin,
    ViewGameUiUnderlay = presentation_view_base + 64,
    ViewGameUiBegin = presentation_view_base + 65,
    ViewGameUiEnd = presentation_view_base + 156,
    ViewActiveText = presentation_view_base + 157,
    ViewMenuOverlayBegin = presentation_view_base + 158,
    ViewMenuOverlayEnd = presentation_view_base + 189,
    ViewModalBegin = presentation_view_base + 190,
    ViewModalEnd = presentation_view_base + 221,
    ViewTransitionUiBegin = presentation_view_base + 222,
    ViewTransitionUiEnd = presentation_view_base + 237,
    ViewFullGamePostprocessBegin = presentation_view_base + 238,
    ViewFullGamePostprocessEnd = presentation_view_base + 241,
    ViewFullGamePostprocessComposite = ViewFullGamePostprocessBegin,
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    ViewEditorGizmoBegin = presentation_view_base + 242,
    ViewEditorGizmoForemost = ViewEditorGizmoBegin + 1,
    ViewEditorCameraPreview = ViewEditorGizmoBegin + 2,
#endif
    ViewRmlDebugBegin = presentation_view_base + 242 + editor_gizmo_view_count,
    ViewRmlDebugEnd = presentation_view_base + 247 + editor_gizmo_view_count,
    ViewRmlDebuggerHostBegin = presentation_view_base + 248 + editor_gizmo_view_count,
    ViewRmlDebuggerHostEnd = presentation_view_base + 254 + editor_gizmo_view_count,
    // Capture suppresses the debug plane, freeing these views for resize/readback.
    ViewScreenshotResize = presentation_view_base + 253 + editor_gizmo_view_count,
    ViewScreenshotReadback = presentation_view_base + 254 + editor_gizmo_view_count,
    ViewScreenshotPresent = presentation_view_base + 255 + editor_gizmo_view_count,
    ViewDebugUI = presentation_view_base + 255 + editor_gizmo_view_count,
    ViewGameLayerBackground = ViewWorldTargetBackground,
    ViewGameLayerMain = ViewWorldTargetContent,
    ViewTextLab = ViewGameUiUnderlay,
    ViewGameLayerForeground = ViewWorldNativeOverlay,
    ViewGameLayerUIOverlay = ViewGameUiUnderlay,
    ViewRuntimeUIBegin = ViewGameUiBegin,
    ViewRuntimeUIEnd = ViewModalEnd,
};

} // namespace noveltea::bgfx_backend
