#pragma once
#ifndef NOVELTEA_DEVTOOLS_SNAPSHOT_HPP
#define NOVELTEA_DEVTOOLS_SNAPSHOT_HPP

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/devtools_rmlui_snapshot.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"
#include "noveltea/surface.hpp"
#include "noveltea/render_diagnostics.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace noveltea::devtools {

struct RuntimeDeferredVideoWait {
    std::uint64_t session_generation = 0;
    std::uint64_t wait_generation = 0;
    std::vector<std::string> asset_ids;
};

struct RuntimeDebugSnapshot {
    runtime::RuntimePublication publication;
    core::Diagnostics diagnostics;
    bool preview_running = false;
    std::optional<RuntimeDeferredVideoWait> deferred_video_wait;
    std::vector<std::string> simulated_videos;
};

struct DevtoolsHostSnapshot {
    HostSurfaceMetrics surface{};
    std::string platform;
    std::string renderer;
    RendererDeviceDiagnostics gpu;
    VideoHardwareDiagnostics video_hardware;
    std::vector<VideoOccurrenceDiagnostics> video_occurrences;
    std::optional<std::uint64_t> host_generation;
};

struct DevtoolsInputSnapshot {
    Vec2 reference_pointer{};
    bool pointer_valid = false;
    std::string last_event;
    bool debug_processed = false;
    bool debug_consumed = false;
    bool runtime_ui_processed = false;
    bool runtime_ui_consumed = false;
    bool runtime_ui_wants_pointer = false;
    bool gameplay_event = false;
    bool gameplay_admitted = false;
    std::string gameplay_block_reason = "none";
    std::optional<std::string> governing_layout;
    std::string governing_layout_mode = "none";
};

struct DevtoolsWorldHotspotSnapshot {
    std::string identity;
    std::string label;
    bool condition_eligible = false;
    bool target_available = false;
    std::string target;
    std::string highlight;
    std::optional<std::string> cursor;
    bool prepared_hit_target = false;
    std::optional<std::uint32_t> hit_test_order;
    std::optional<std::int32_t> input_order;
    std::string hit_shape = "none";
    std::optional<double> hit_shape_x;
    std::optional<double> hit_shape_y;
    std::optional<double> hit_shape_width;
    std::optional<double> hit_shape_height;
    std::optional<float> hit_bounds_x;
    std::optional<float> hit_bounds_y;
    std::optional<float> hit_bounds_width;
    std::optional<float> hit_bounds_height;
    bool under_pointer = false;
    bool hovered = false;
    bool pressed = false;
};

struct DevtoolsStageNodeSnapshot {
    core::StageNodeKey key;
    core::AuthoredStageNodeId authored;
    core::StageOccurrenceId occurrence;
    std::optional<core::StageOccurrenceId> parent;
    bool visible;
    std::vector<std::string> attachments;
    bool transient = false;
    std::optional<std::string> controller_state{};
    std::optional<std::string> controller_fault{};
};

struct DevtoolsStageOutputSnapshot {
    core::StageOccurrenceId camera;
    Rect viewport;
    std::optional<core::RenderSurfaceId> surface;
    std::string projection;
    bool admits_input;
    std::vector<core::EvaluatedStageNode> transforms;
};

struct DevtoolsStageSnapshot {
    Vec2 reference_pointer{};
    bool pointer_valid = false;
    bool capture_active = false;
    std::optional<std::string> under_pointer;
    std::optional<std::string> hovered;
    std::optional<std::string> pressed;
    std::vector<DevtoolsWorldHotspotSnapshot> hotspots;
    std::vector<DevtoolsStageNodeSnapshot> nodes;
    std::vector<DevtoolsStageOutputSnapshot> outputs;
    std::optional<core::SpatialHitResult> hit;
    std::optional<std::string> controller_mode{};
};

struct DevtoolsToolingSnapshot {
    bool preview_running = false;
    bool render_perf_logging = false;
    bool vsync = true;
    bool native_debug_ui_available = false;
    bool native_debug_ui_enabled = false;
};

struct DevtoolsSnapshot {
    DevtoolsHostSnapshot host;
    DevtoolsInputSnapshot input;
    std::vector<DevtoolsRmlUiContextSnapshot> rmlui;
    RmlUiDebuggerSnapshot rmlui_debugger;
    DevtoolsStageSnapshot stage;
    DevtoolsToolingSnapshot tooling;
    std::optional<RuntimeDebugSnapshot> runtime;
};

} // namespace noveltea::devtools

#endif // NOVELTEA_DEVTOOLS_SNAPSHOT_HPP
