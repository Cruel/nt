#include "viewport_edit_overlay.hpp"
#include "viewport_zoom_motion.hpp"

#include "noveltea/animation/tween_service.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/engine_tooling.hpp"
#include "noveltea/stage_presentation.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>
#include <emscripten/emscripten.h>
#include <nlohmann/json.hpp>

namespace noveltea::editor_preview {
extern Engine* g_engine;

namespace {
ViewportEditOverlay overlay;
std::optional<std::uint64_t> generation;
std::string result_json;
struct RoomViewportGesture {
    std::uint64_t generation;
    std::string project, record, revision, lease;
    std::string id;
    std::vector<core::RoomAuthoringTarget> targets;
    std::optional<BoundsCorner> corner;
    RoomGeometryGesture plan;
    core::CanvasStageOutputFrame basis;
    Vec2 start;
    Vec2 last_delta{};
    RoomGeometrySample last_sample;
};
std::optional<RoomViewportGesture> room_gesture;
struct ReleasedRoomGesture {
    std::string id;
    std::vector<core::RoomAuthoringTarget> targets;
    std::optional<BoundsCorner> corner;
    Vec2 delta;
};
std::vector<ReleasedRoomGesture> room_released;
RoomGeometrySample room_released_sample;
struct RoomViewportLease {
    std::uint64_t generation;
    std::string project, record, revision, lease;
    std::vector<RoomSemanticPick> selection;
    bool suspended = false;
};
std::optional<RoomViewportLease> room_edit_lease;
core::StageViewOverrides room_workspace_views;
std::string room_workspace_project, room_workspace_record, room_workspace_lease;
std::optional<std::pair<Vec2, Vec2>> room_marquee;

bool apply_room_workspace(std::uint64_t current)
{
    if (!g_engine)
        return false;
    auto samples = room_released_sample;
    if (room_gesture && room_gesture->generation == current)
        samples.merge(room_gesture->last_sample);
    if (samples.transforms.empty() && samples.bounds.empty() && room_workspace_views.empty()) {
        EngineTooling::clear_focused_room_samples(*g_engine);
        return true;
    }
    return EngineTooling::set_focused_room_samples(*g_engine, current,
                                                   std::move(samples.transforms),
                                                   room_workspace_views, std::move(samples.bounds));
}

void cancel_room_gesture()
{
    room_gesture.reset();
    room_marquee.reset();
    if (!g_engine)
        return;
    const auto view = EngineTooling::focused_room_view(*g_engine);
    if (view && room_edit_lease && room_edit_lease->generation == view->generation)
        (void)apply_room_workspace(view->generation);
    else
        EngineTooling::clear_focused_room_samples(*g_engine);
}

void clear_room_releases()
{
    room_released.clear();
    room_released_sample = {};
    cancel_room_gesture();
}

void clear_room_edit(bool preserve_workspace = false)
{
    room_gesture.reset();
    room_released.clear();
    room_released_sample = {};
    room_marquee.reset();
    room_edit_lease.reset();
    if (!preserve_workspace) {
        room_workspace_views.clear();
        room_workspace_project.clear();
        room_workspace_record.clear();
        room_workspace_lease.clear();
        if (g_engine)
            EngineTooling::clear_focused_room_samples(*g_engine);
    }
    if (g_engine)
        EngineTooling::clear_focused_room_overlay(*g_engine);
}

// Reconstruct the unretired FIFO from semantic targets against the new
// committed Room, rather than rebasing synthetic Stage occurrence IDs.
bool replay_room_releases(const RealizedStageFrame& frame, std::uint64_t next_generation,
                          std::string_view next_revision)
{
    if (!frame.snapshot || frame.snapshot->stages.size() != 1)
        return false;
    const auto& stage = frame.snapshot->stages.front();
    const auto output = std::ranges::find_if(frame.outputs, [&](const auto& candidate) {
        return !candidate.surface && !candidate.world && candidate.geometry.stage == stage.key;
    });
    if (output == frame.outputs.end())
        return false;
    RoomGeometrySample accumulated;
    for (const auto& entry : room_released) {
        const auto plan = RoomGeometryGesture::begin(stage, output->geometry, entry.targets,
                                                     entry.corner, &accumulated, entry.id);
        const auto sample = plan ? plan->sample(entry.delta) : std::nullopt;
        if (!sample)
            return false;
        accumulated.merge(*sample);
    }
    room_released_sample = std::move(accumulated);
    if (room_gesture) {
        auto& active = *room_gesture;
        auto plan = RoomGeometryGesture::begin(stage, output->geometry, active.targets,
                                               active.corner, &room_released_sample, active.id);
        auto sample = plan ? plan->sample(active.last_delta) : std::nullopt;
        if (!sample)
            return false;
        active.generation = next_generation;
        active.revision = next_revision;
        active.plan = std::move(*plan);
        active.last_sample = std::move(*sample);
    }
    return true;
}

std::optional<core::RoomAuthoringTarget> room_edit_target(const nlohmann::json& json)
{
    const auto kind = core::json_access::member_as<std::string>(json, "kind");
    const auto id = core::json_access::member_as<std::string>(json, "id");
    if (!kind || !id || json.size() != 2)
        return std::nullopt;
    const auto decode = [&]<class Id>() -> std::optional<core::RoomAuthoringTarget> {
        auto parsed = Id::create(*id);
        return parsed ? std::optional<core::RoomAuthoringTarget>{parsed.value()} : std::nullopt;
    };
    if (*kind == "placement" || *kind == "placement-layout")
        return decode.template operator()<core::RoomPlacementId>();
    if (*kind == "anchor")
        return decode.template operator()<core::RoomAnchorId>();
    if (*kind == "interactable")
        return decode.template operator()<core::RoomInteractableEntryId>();
    if (*kind == "prop")
        return decode.template operator()<core::RoomPropId>();
    if (*kind == "cast")
        return decode.template operator()<core::RoomCastEntryId>();
    if (*kind == "environment")
        return decode.template operator()<core::RoomEnvironmentId>();
    if (*kind == "overlay")
        return decode.template operator()<core::RoomOverlayId>();
    if (*kind == "hotspot")
        return decode.template operator()<core::HotspotId>();
    return std::nullopt;
}

std::optional<std::vector<RoomSemanticPick>> room_edit_selection(const nlohmann::json& value)
{
    if (!value.is_array())
        return std::nullopt;
    std::vector<RoomSemanticPick> selection;
    for (const auto& item : value) {
        const auto target = room_edit_target(item);
        if (!target)
            return std::nullopt;
        const bool layout =
            core::json_access::member_as<std::string>(item, "kind") == "placement-layout";
        const RoomSemanticPick pick{*target, std::nullopt, layout};
        if (std::ranges::find(selection, pick) != selection.end())
            return std::nullopt;
        selection.push_back(pick);
    }
    return selection;
}
core::StageViewOverrides workspace_views;
std::string workspace_project, workspace_record, workspace_lease;
std::optional<core::CompositionId> composition_owner;
// A lease is input authority, not the identity of a camera. Keep only
// camera overrides across deconfiguration; never retain gesture overlays,
// selection or input authority here. The dormant snapshot is generation
// scoped so an occurrence ID cannot be reused for a different camera.
struct RetainedWorkspace {
    std::string project, record;
    std::optional<core::CompositionId> composition;
    std::uint64_t generation;
    core::StageViewOverrides views;
};
std::optional<RetainedWorkspace> retained_workspace;
struct PendingWorkspaceZoom {
    core::StageOccurrenceId camera;
    std::uint64_t generation;
    Rect viewport;
    Vec2 anchor;
    std::optional<Vec3> orbit_target;
    WorkspaceZoomMotion motion;
    std::chrono::steady_clock::time_point last_sample;
};
std::optional<PendingWorkspaceZoom> workspace_zoom;

std::optional<core::StageNodeAddress> selected_address;
std::optional<core::StageNodeKey> hovered_node;
bool show_grid = true;
std::vector<core::StageNodeAddress> selected_addresses;
bool active_group = false;
bool pivot_edit = false;
std::optional<Vec2> hover_point;
struct Marquee {
    core::StageMountKey stage;
    core::StageOccurrenceId camera;
    Vec2 start;
    Vec2 end;
};
std::optional<Marquee> marquee;
std::optional<std::uint64_t> configured_generation;
EditOperation selected_operation;
EditOperation effective_operation()
{
    if (selected_addresses.size() > 1)
        return {.tool = EditTool::Move, .orientation = EditOrientation::World};
    return selected_operation;
}
EditOperation world_group_operation()
{
    auto operation = selected_operation;
    if (operation.tool == EditTool::Pivot)
        operation.tool = EditTool::Move;
    operation.axis = EditAxis::Free;
    return operation;
}
bool effective_pivot_edit() { return pivot_edit && selected_addresses.size() == 1; }
struct GizmoHover {
    core::StageMountKey stage;
    core::StageOccurrenceId camera;
    EditOperation operation;
};
std::optional<GizmoHover> gizmo_hover;
struct ViewportStyles {
    WorldViewportStyle world, canvas;
};
ViewportStyles viewport_styles;
std::optional<ViewportStyles> pending_viewport_styles;
bool show_hit_regions = false;
struct HitRegionFade {
    animation::TweenService tweens;
    animation::TweenHandle handle;
    std::chrono::steady_clock::time_point last_sample;
};
std::optional<HitRegionFade> hit_region_fade;

void set_hit_region_visibility(int mode)
{
    if (mode == 2) {
        // Only a transition from visible starts a fade. Unrelated style
        // updates must not restart an already fading or hidden diagnostic.
        if (show_hit_regions) {
            auto& fade = hit_region_fade.emplace();
            const auto started =
                fade.tweens.start_scalar({.from = 1.f,
                                          .to = 0.f,
                                          .duration = std::chrono::milliseconds{500},
                                          .easing = animation::TweenEasing::SineInOut});
            if (started) {
                fade.handle = started.value();
                fade.last_sample = std::chrono::steady_clock::now();
            } else {
                hit_region_fade.reset();
            }
        }
        show_hit_regions = false;
    } else {
        show_hit_regions = mode == 1;
        hit_region_fade.reset();
    }
}

float hit_region_opacity()
{
    if (show_hit_regions)
        return 1.f;
    if (!hit_region_fade)
        return 0.f;
    auto& fade = *hit_region_fade;
    const auto now = std::chrono::steady_clock::now();
    fade.tweens.advance(
        std::chrono::duration_cast<std::chrono::microseconds>(now - fade.last_sample));
    fade.last_sample = now;
    const auto sample = fade.tweens.sample(fade.handle);
    if (!sample || sample->completed) {
        hit_region_fade.reset();
        return 0.f;
    }
    return sample->value;
}

const WorldViewportStyle& current_viewport_style(bool world = true)
{
    // The gesture owns its admitted geometry until release/cancel. Neither
    // reconfigure the document nor disturb the sampled frame for appearance.
    if (pending_viewport_styles && !overlay.dragging()) {
        viewport_styles = *pending_viewport_styles;
        pending_viewport_styles.reset();
        gizmo_hover.reset();
    }
    return world ? viewport_styles.world : viewport_styles.canvas;
}

std::optional<Color> parse_editor_color(std::string_view hex)
{
    if (hex.size() != 7 || hex.front() != '#')
        return std::nullopt;
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    std::array<float, 3> rgb{};
    for (std::size_t i = 0; i < rgb.size(); ++i) {
        const auto hi = digit(hex[2 * i + 1]), lo = digit(hex[2 * i + 2]);
        if (hi < 0 || lo < 0)
            return std::nullopt;
        rgb[i] = static_cast<float>(16 * hi + lo) / 255;
    }
    return Color{rgb[0], rgb[1], rgb[2], 1};
}

std::optional<WorldViewportStyle> parse_world_style(const nlohmann::json& json)
{
    if (!json.is_object() || json.size() != 9)
        return std::nullopt;
    const auto radius = core::json_access::member_as<float>(json, "gizmoSize");
    const auto thickness = core::json_access::member_as<float>(json, "gizmoThickness");
    const auto opacity = core::json_access::member_as<float>(json, "gizmoOpacity");
    const auto tolerance = core::json_access::member_as<float>(json, "pickTolerance");
    const auto width = core::json_access::member_as<float>(json, "outlineWidth");
    const auto mode = core::json_access::member_as<std::string>(json, "selectionStyle");
    const auto editable = core::json_access::member_as<std::string>(json, "editableColor");
    const auto read_only = core::json_access::member_as<std::string>(json, "readOnlyColor");
    const auto occluded = core::json_access::member_as<bool>(json, "occludedBounds");
    if (!radius || !thickness || !opacity || !tolerance || !width || !mode || !editable ||
        !read_only || !occluded || (*mode != "silhouette" && *mode != "bounds" && *mode != "both"))
        return std::nullopt;
    const auto editable_color = parse_editor_color(*editable),
               read_only_color = parse_editor_color(*read_only);
    if (!editable_color || !read_only_color)
        return std::nullopt;
    const WorldViewportStyle style{{*radius, *thickness, *opacity, *tolerance},
                                   {*mode == "silhouette" ? EditorSelectionStyle::Silhouette
                                    : *mode == "bounds"   ? EditorSelectionStyle::Bounds
                                                          : EditorSelectionStyle::Both,
                                    *width, *editable_color, *read_only_color, *occluded}};
    return valid_world_viewport_style(style) ? std::optional{style} : std::nullopt;
}

EditOperation compensated_pivot_operation()
{
    return {.tool = EditTool::Pivot, .compensated_pivot = true};
}

std::optional<EditOperation> parse_operation(const char* tool, const char* axis)
{
    const std::string_view t = tool ? tool : "select", a = axis ? axis : "free";
    if ((t != "select" && t != "move" && t != "rotate" && t != "scale" && t != "pivot") ||
        (a != "free" && a != "x" && a != "y" && a != "z"))
        return std::nullopt;
    return EditOperation{t == "select"   ? EditTool::Select
                         : t == "rotate" ? EditTool::Rotate
                         : t == "scale"  ? EditTool::Scale
                         : t == "pivot"  ? EditTool::Pivot
                                         : EditTool::Move,
                         a == "x"   ? EditAxis::X
                         : a == "y" ? EditAxis::Y
                         : a == "z" ? EditAxis::Z
                                    : EditAxis::Free};
}

std::optional<core::StageNodeAddress> parse_address(const char* json,
                                                    bool standalone = composition_owner.has_value())
{
    if (!json)
        return std::nullopt;
    const auto path = nlohmann::json::parse(json, nullptr, false);
    if (!path.is_array() || path.size() > core::max_stage_node_depth)
        return std::nullopt;
    core::StageNodeAddress address;
    if (standalone)
        address.composition_instances.push_back(
            {core::StageNodeId::create("preview-instance").value()});
    for (const auto& part : path) {
        const auto segment = core::json_access::get<std::string>(part);
        if (!segment)
            return std::nullopt;
        if (*segment == "composition:") {
            if (address.terminal.empty())
                return std::nullopt;
            address.composition_instances.push_back(std::move(address.terminal));
            address.terminal.clear();
        } else {
            auto id = core::StageNodeId::create(*segment);
            if (!id)
                return std::nullopt;
            address.terminal.push_back(std::move(id).value());
        }
    }
    if (address.terminal.empty())
        return std::nullopt;
    return address;
}

const core::MountedStageNode* selected_node(const core::MountedStage& stage)
{
    if (!selected_address)
        return nullptr;
    const auto it = std::ranges::find_if(
        stage.nodes, [&](const auto& node) { return node.key.address == *selected_address; });
    return it == stage.nodes.end() ? nullptr : &*it;
}

nlohmann::json address_json(const core::StageNodeAddress& address)
{
    nlohmann::json path = nlohmann::json::array();
    std::size_t first = 0;
    if (composition_owner) {
        // Synthetic camera and root mount have no authored counterpart.
        if (address.composition_instances.empty() ||
            address.composition_instances.front() !=
                core::StageNodePath{core::StageNodeId::create("preview-instance").value()})
            return path;
        first = 1;
    }
    for (std::size_t i = first; i < address.composition_instances.size(); ++i) {
        const auto& segment = address.composition_instances[i];
        for (const auto& id : segment)
            path.push_back(id.text());
        path.push_back("composition:");
    }
    for (const auto& id : address.terminal)
        path.push_back(id.text());
    return path;
}

void select_addresses(std::vector<core::StageNodeAddress> addresses)
{
    hovered_node.reset();
    gizmo_hover.reset();
    hover_point.reset();
    selected_addresses = std::move(addresses);
    selected_address =
        selected_addresses.empty() ? std::nullopt : std::optional{selected_addresses.back()};
}

bool parse_selection(const char* json, bool standalone = composition_owner.has_value())
{
    if (!json)
        return false;
    const auto paths = nlohmann::json::parse(json, nullptr, false);
    if (!paths.is_array() || paths.size() > 8192)
        return false;
    std::vector<core::StageNodeAddress> addresses;
    if (!paths.empty() && paths.front().is_string()) {
        const auto address = parse_address(json, standalone);
        if (!address)
            return false;
        addresses.push_back(*address);
    } else
        for (const auto& path : paths) {
            const auto address = parse_address(path.dump().c_str(), standalone);
            if (!address || std::ranges::find(addresses, *address) != addresses.end())
                return false;
            addresses.push_back(*address);
        }
    select_addresses(std::move(addresses));
    return true;
}

bool selected(const core::MountedStageNode& node)
{
    return std::ranges::find(selected_addresses, node.key.address) != selected_addresses.end();
}

void line(QuadBatch& batch, Vec2 a, Vec2 b, Color color, Rect clip, float thickness = 1.5f)
{
    // Clip before expanding the line into an affine quad.
    const float dx = b.x - a.x, dy = b.y - a.y;
    float begin = 0, end = 1;
    const auto edge = [&](float p, float q) {
        if (std::abs(p) < 1e-6f)
            return q >= 0;
        const auto t = q / p;
        if (p < 0)
            begin = std::max(begin, t);
        else
            end = std::min(end, t);
        return begin <= end;
    };
    if (!edge(-dx, a.x - clip.x) || !edge(dx, clip.x + clip.width - a.x) ||
        !edge(-dy, a.y - clip.y) || !edge(dy, clip.y + clip.height - a.y))
        return;
    const auto start = a;
    a = {start.x + dx * begin, start.y + dy * begin};
    b = {start.x + dx * end, start.y + dy * end};
    const float length = std::hypot(dx, dy);
    if (!std::isfinite(length) || length < 1e-4f)
        return;
    const Vec2 normal{-dy / length * thickness, dx / length * thickness};
    QuadCommand quad;
    quad.color = color;
    quad.affine_corners = std::array<Vec2, 4>{{{a.x + normal.x, a.y + normal.y},
                                               {b.x + normal.x, b.y + normal.y},
                                               {b.x - normal.x, b.y - normal.y},
                                               {a.x - normal.x, a.y - normal.y}}};
    quad.rect = {a.x, a.y, std::max(1.0f, std::abs(dx)), std::max(1.0f, std::abs(dy))};
    batch.draw(std::move(quad));
}

void canvas_selection_outline(QuadBatch& batch, const CanvasOutline& outline, Color color,
                              Rect viewport, float width)
{
    for (const auto& corners : canvas_centered_outline(outline, width, viewport)) {
        QuadCommand quad;
        quad.color = color;
        quad.affine_corners = corners;
        quad.rect = {corners[0].x, corners[0].y, 1, 1};
        batch.draw(std::move(quad));
    }
}

std::optional<CanvasOutline> room_resize_outline(const core::MountedStage& stage,
                                                 const core::CanvasStageOutputFrame& output)
{
    if (!room_edit_lease || room_edit_lease->selection.size() != 1)
        return std::nullopt;
    const auto& pick = room_edit_lease->selection.front();
    if (pick.layout_placeholder || std::holds_alternative<core::RoomCastEntryId>(pick.target) ||
        std::holds_alternative<core::RoomOverlayId>(pick.target) ||
        std::holds_alternative<core::HotspotId>(pick.target))
        return std::nullopt;
    const auto node = std::ranges::find_if(
        stage.nodes, [&](const auto& item) { return item.room_authoring_target == pick.target; });
    if (node == stage.nodes.end() || !editable_canvas_bounds(*node))
        return std::nullopt;
    return project_canvas_bounds(output, *node, *editable_canvas_bounds(*node));
}

QuadBatch room_geometry_overlay(const RealizedStageFrame& frame)
{
    QuadBatch batch;
    if (!room_edit_lease || !frame.snapshot || frame.snapshot->stages.size() != 1)
        return batch;
    const auto& stage = frame.snapshot->stages.front();
    const float unit = EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
    const auto selected = [](const core::RoomAuthoringTarget& target, bool layout = false) {
        return std::ranges::any_of(room_edit_lease->selection, [&](const auto& item) {
            return item.target == target && item.layout_placeholder == layout;
        });
    };
    const auto dashed_rect = [&](const CanvasOutline& outline, Color color, Rect viewport,
                                 float thickness) {
        for (std::size_t i = 0; i < outline.size(); ++i) {
            const auto a = outline[i], b = outline[(i + 1) % outline.size()];
            const float length = std::hypot(b.x - a.x, b.y - a.y);
            if (!std::isfinite(length) || length < 1e-4f)
                continue;
            const float step = std::max(8.f * unit, 1.f);
            for (float d = 0; d < length; d += step * 2.f) {
                const float t0 = d / length;
                const float t1 = std::min(d + step, length) / length;
                line(batch, {a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0},
                     {a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1}, color, viewport, thickness);
            }
        }
    };
    const Color highlight{.25f, .8f, 1, 1};
    for (const auto& realized : frame.outputs) {
        if (realized.surface || realized.world || realized.geometry.stage != stage.key)
            continue;
        const auto& output = realized.geometry;
        for (const auto& node : stage.nodes) {
            if (!node.room_authoring_target || !node.canvas_bounds)
                continue;
            const auto& target = *node.room_authoring_target;
            const bool is_placement = std::holds_alternative<core::RoomPlacementId>(target);
            const bool is_anchor = std::holds_alternative<core::RoomAnchorId>(target);
            const bool active = selected(target, false);
            const bool layout_active =
                is_placement && node.authoring_layout_placeholder && selected(target, true);
            if (!active && !layout_active && !is_placement && !is_anchor)
                continue;
            const auto outline = project_canvas_bounds(output, node, *node.canvas_bounds);
            if (!outline)
                continue;
            if (is_anchor) {
                const Color anchor_color = active ? highlight : Color{1.f, .75f, .25f, .9f};
                canvas_selection_outline(batch, *outline, anchor_color, output.viewport,
                                         (active ? 2.f : 1.25f) * unit);
                const Vec2 center{((*outline)[0].x + (*outline)[2].x) * .5f,
                                  ((*outline)[0].y + (*outline)[2].y) * .5f};
                const float arm = 6.f * unit;
                line(batch, {center.x - arm, center.y}, {center.x + arm, center.y}, anchor_color,
                     output.viewport, unit);
                line(batch, {center.x, center.y - arm}, {center.x, center.y + arm}, anchor_color,
                     output.viewport, unit);
                continue;
            }
            if (is_placement && node.authoring_layout_placeholder) {
                const Color layout_color = layout_active ? highlight : Color{.75f, .55f, 1.f, .85f};
                const Color cross_color = layout_active ? highlight : Color{.75f, .55f, 1.f, .45f};
                line(batch, (*outline)[0], (*outline)[2], cross_color, output.viewport, unit);
                line(batch, (*outline)[1], (*outline)[3], cross_color, output.viewport, unit);
                if (active || layout_active)
                    canvas_selection_outline(batch, *outline, highlight, output.viewport,
                                             2.f * unit);
                else
                    dashed_rect(*outline, layout_color, output.viewport, 1.25f * unit);
                continue;
            }
            if (active)
                canvas_selection_outline(batch, *outline, highlight, output.viewport, 2.f * unit);
            else
                dashed_rect(*outline, Color{.65f, .7f, .78f, .75f}, output.viewport, unit);
        }
        // Render Room Hotspot outlines (including inert none draft Hotspots) so
        // they stay visible and selectable in Room Edit while inert at runtime.
        for (const auto& node : stage.nodes) {
            const auto pose = std::ranges::find(output.evaluated_nodes, node.occurrence,
                                                &core::EvaluatedStageNode::occurrence);
            if (pose == output.evaluated_nodes.end() || !core::stage_node_visible(stage, node))
                continue;
            const auto view =
                core::canvas_view_matrix(output.projection, output.camera_world, output.viewport,
                                         node.canvas.zpos, node.canvas.zzoom);
            if (!view)
                continue;
            for (const auto& attachment : node.attachments) {
                const auto* region = std::get_if<core::InputRegion>(&attachment);
                if (!region || !region->room_authoring_hotspot)
                    continue;
                const auto* rect = std::get_if<Rect>(&region->shape);
                if (!rect)
                    continue;
                const auto outline = project_canvas_bounds(output, node, *rect);
                if (!outline)
                    continue;
                const bool active = selected(*region->room_authoring_hotspot);
                if (active)
                    canvas_selection_outline(batch, *outline, highlight, output.viewport,
                                             2.f * unit);
                else
                    dashed_rect(*outline, Color{.25f, .75f, 1.f, .85f}, output.viewport, unit);
            }
        }
        for (const auto& draw : output.sprites) {
            const auto* owner = room_authoring_node(stage, draw.node);
            if (owner && !owner->canvas_bounds && selected(*owner->room_authoring_target))
                canvas_selection_outline(batch, draw.corners, highlight, output.viewport, 2 * unit);
        }
        if (const auto outline = room_resize_outline(stage, output)) {
            for (const auto& point : *outline) {
                const float radius = 4 * unit;
                const float left = std::max(point.x - radius, output.viewport.x);
                const float top = std::max(point.y - radius, output.viewport.y);
                const float right =
                    std::min(point.x + radius, output.viewport.x + output.viewport.width);
                const float bottom =
                    std::min(point.y + radius, output.viewport.y + output.viewport.height);
                if (right > left && bottom > top)
                    batch.draw_colored_quad({left, top, right - left, bottom - top}, highlight);
            }
        }
        if (room_marquee) {
            const auto [a, b] = *room_marquee;
            const float left = std::max(std::min(a.x, b.x), output.viewport.x);
            const float top = std::max(std::min(a.y, b.y), output.viewport.y);
            const float right =
                std::min(std::max(a.x, b.x), output.viewport.x + output.viewport.width);
            const float bottom =
                std::min(std::max(a.y, b.y), output.viewport.y + output.viewport.height);
            if (right > left && bottom > top) {
                batch.draw_colored_quad({left, top, right - left, bottom - top},
                                        Color{.25f, .8f, 1.f, .14f});
                const CanvasOutline box{
                    {{left, top}, {right, top}, {right, bottom}, {left, bottom}}};
                canvas_selection_outline(batch, box, highlight, output.viewport, 1.25f * unit);
            }
        }
    }
    return batch;
}

std::optional<Vec2> node_handle(const core::MountedStage& stage, const RealizedStageOutput& output,
                                const core::MountedStageNode& node)
{
    const auto& evaluated =
        output.world ? output.world->geometry.evaluated_nodes : output.geometry.evaluated_nodes;
    const auto pose = std::ranges::find_if(
        evaluated, [&](const auto& p) { return p.occurrence == node.occurrence; });
    if (pose == evaluated.end())
        return std::nullopt;
    const auto point = core::transform_point(
        pose->transform.world,
        selected_addresses.size() == 1 && selected_operation.tool == EditTool::Pivot && !pivot_edit
            ? Vec3{}
            : pose->transform.local.pivot);
    if (output.world)
        return project_world_point(output.world->geometry, point);
    const auto view =
        core::canvas_view_matrix(output.geometry.projection, output.geometry.camera_world,
                                 output.geometry.viewport, node.canvas.zpos, node.canvas.zzoom);
    if (!view)
        return std::nullopt;
    const auto p = core::transform_point(*view, point);
    return Vec2{p.x, p.y};
}

// Canvas handles retain their established default proportions. The shared
// 80px World radius maps to the existing 42px Canvas axis/ring radius.
float canvas_size(float logical, float reference_per_logical)
{
    return logical * (current_viewport_style(false).gizmo.radius / 80.f) * reference_per_logical;
}

float canvas_thickness(float logical, float reference_per_logical)
{
    return canvas_size(logical, reference_per_logical) *
           (current_viewport_style(false).gizmo.thickness / 1.5f);
}

float canvas_pick_radius(float default_radius, float reference_per_logical)
{
    const auto& style = current_viewport_style(false).gizmo;
    const auto nominal = canvas_thickness(default_radius - 4.2f, reference_per_logical);
    const auto extra =
        style.pick_tolerance == 0
            ? 0.f
            : std::max(3.f * reference_per_logical,
                       canvas_size(42.f, reference_per_logical) * style.pick_tolerance);
    return nominal + extra;
}

// Resize markers must remain recognizable even when the user chooses
// extremely thin axis shafts. Their visible square and hit region share
// the same minimum footprint, independent of selection outline width.
float canvas_resize_handle_size(float ui) { return std::max(8.f * ui, canvas_thickness(7.f, ui)); }

float canvas_resize_pick_radius(float ui)
{
    const float nominal = canvas_thickness(3.8f, ui);
    const float padding = canvas_pick_radius(8, ui) - nominal;
    return std::max(nominal, canvas_resize_handle_size(ui) * .70710678f) + padding;
}

Color canvas_gizmo_color(Color color)
{
    color.a *= current_viewport_style(false).gizmo.opacity;
    return color;
}

struct AxisHandle {
    EditAxis axis;
    Vec2 tip;
    Color color;
};
std::vector<AxisHandle> axis_handles(const RealizedStageOutput& output,
                                     const core::MountedStageNode& node, Vec2 center,
                                     EditOperation operation)
{
    if (output.world)
        return {};
    if (operation.tool == EditTool::Select)
        operation.tool = EditTool::Move;
    const auto& evaluated = output.geometry.evaluated_nodes;
    const auto pose = std::ranges::find_if(
        evaluated, [&](const auto& p) { return p.occurrence == node.occurrence; });
    if (pose == evaluated.end())
        return {};
    const auto origin = core::transform_point(
        pose->transform.world,
        operation.tool == EditTool::Pivot ? Vec3{} : pose->transform.local.pivot);
    std::vector<AxisHandle> handles;
    const std::array axes{EditAxis::X, EditAxis::Y, EditAxis::Z};
    const std::array colors{Color{1, .3f, .3f, 1}, Color{.3f, 1, .4f, 1}, Color{.35f, .6f, 1, 1}};
    for (int i = 0; i < 3; ++i) {
        const auto axis = axes[i];
        if (operation.tool == EditTool::Rotate ? i != 2 : i == 2)
            continue;
        if (operation.axis != EditAxis::Free && operation.axis != axis)
            continue;
        Vec3 direction{i == 0 ? 1.0f : 0, i == 1 ? 1.0f : 0, i == 2 ? 1.0f : 0};
        if (operation.tool != EditTool::Move || operation.orientation == EditOrientation::Local)
            direction = core::transform_vector(pose->transform.world, direction);
        if (operation.tool == EditTool::Pivot)
            direction = {-direction.x, -direction.y, -direction.z};
        const auto length = std::sqrt(direction.x * direction.x + direction.y * direction.y +
                                      direction.z * direction.z);
        if (!std::isfinite(length) || length < 1e-6f)
            continue;
        const Vec3 endpoint{origin.x + direction.x / length, origin.y + direction.y / length,
                            origin.z + direction.z / length};
        std::optional<Vec2> projected;
        if (auto view = core::canvas_view_matrix(
                output.geometry.projection, output.geometry.camera_world, output.geometry.viewport,
                node.canvas.zpos, node.canvas.zzoom)) {
            const auto p = core::transform_point(*view, endpoint);
            projected = Vec2{p.x, p.y};
        }
        float dx = projected ? projected->x - center.x : 0,
              dy = projected ? projected->y - center.y : 0;
        const auto magnitude = std::hypot(dx, dy);
        if (magnitude < 1e-4f) {
            dx = 0.7071f;
            dy = 0.7071f;
        } else {
            dx /= magnitude;
            dy /= magnitude;
        }
        const float radius =
            output.world
                ? 42
                : canvas_size(42,
                              EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine));
        handles.push_back({axis, {center.x + dx * radius, center.y + dy * radius}, colors[i]});
    }
    return handles;
}

std::optional<EditAxis> hit_axis(const RealizedStageOutput& output,
                                 const core::MountedStageNode& node, Vec2 center, Vec2 pointer,
                                 EditOperation operation)
{
    std::optional<EditAxis> result;
    float nearest =
        output.world ? 14
                     : canvas_pick_radius(
                           10, EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine));
    for (const auto& handle : axis_handles(output, node, center, operation)) {
        const auto distance = std::hypot(handle.tip.x - pointer.x, handle.tip.y - pointer.y);
        if (distance < nearest) {
            nearest = distance;
            result = handle.axis;
        }
    }
    return result;
}

std::vector<GizmoHandle> selected_world_gizmo(const core::MountedStage& stage,
                                              const RealizedStageOutput& output,
                                              const core::StageEvaluationSamples& samples)
{
    if (!output.world || selected_addresses.empty())
        return {};
    const auto& geometry = output.world->geometry;
    if (selected_addresses.size() > 1) {
        std::vector<core::StageOccurrenceId> occurrences;
        for (const auto& address : selected_addresses) {
            const auto node = std::ranges::find_if(
                stage.nodes, [&](const auto& item) { return item.key.address == address; });
            if (node == stage.nodes.end())
                return {};
            occurrences.push_back(node->occurrence);
        }
        const auto operation = world_group_operation();
        const auto selection =
            overlay.world_group_selection(stage, geometry, occurrences, operation.orientation);
        if (!selection)
            return {};
        auto handles =
            world_gizmo(geometry, selection->centroid, selection->frame, {}, operation,
                        current_viewport_style().gizmo,
                        EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine), true);
        std::erase_if(handles, [&](const auto& handle) {
            return !overlay.world_group_operation_eligible(*selection, geometry, handle.operation);
        });
        return handles;
    }
    const auto evaluated = [&](core::StageOccurrenceId id) {
        return std::ranges::find(geometry.evaluated_nodes, id,
                                 &core::EvaluatedStageNode::occurrence);
    };
    Vec3 centroid{};
    auto parent = core::identity_matrix;
    core::Transform local{};
    const core::MountedStageNode* single_node = nullptr;
    for (const auto& address : selected_addresses) {
        const auto node = std::ranges::find_if(
            stage.nodes, [&](const auto& n) { return n.key.address == address; });
        if (node == stage.nodes.end() || !core::stage_node_visible(stage, *node))
            return {};
        single_node = &*node;
        const auto pose = evaluated(node->occurrence);
        if (pose == geometry.evaluated_nodes.end())
            return {};
        const auto authored_parent = authored_parent_world(stage, geometry, *node);
        if (!authored_parent)
            return {};
        parent = *authored_parent;
        if (!core::inverse_affine(parent))
            return {};
        local = pose->transform.local;
        const auto pivot =
            selected_addresses.size() == 1 && selected_operation.tool == EditTool::Pivot
                ? core::transform_point(pose->transform.world, {})
                : core::transform_point(parent, local.position);
        centroid = {centroid.x + pivot.x, centroid.y + pivot.y, centroid.z + pivot.z};
    }
    const auto count = static_cast<float>(selected_addresses.size());
    centroid = {centroid.x / count, centroid.y / count, centroid.z / count};
    auto operation = effective_operation();
    const auto& style = current_viewport_style().gizmo;
    const auto reference_per_logical =
        EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
    if (operation.tool == EditTool::Pivot)
        operation.orientation = EditOrientation::Local;
    auto handles =
        world_gizmo(geometry, centroid, parent, local, operation, style, reference_per_logical);
    std::erase_if(handles, [&](const auto& h) {
        return !overlay.can_transform(stage, *single_node, h.operation, &samples);
    });
    return handles;
}

std::optional<EditOperation> world_handle_hit(const core::MountedStage& stage,
                                              const RealizedStageOutput& output, Vec2 point,
                                              const core::StageEvaluationSamples& samples)
{
    if (!output.world)
        return std::nullopt;
    const auto& geometry = output.world->geometry;
    return pick_world_gizmo(selected_world_gizmo(stage, output, samples), geometry, point);
}

void world_helper_segment(QuadBatch& batch, const core::WorldStageOutputFrame& geometry, Vec3 a,
                          Vec3 b, Color color, bool dashed = false)
{
    const auto segment = project_world_segment(geometry, a, b);
    if (!segment)
        return;
    const auto start = (*segment)[0], end = (*segment)[1];
    if (!dashed) {
        line(batch, start, end, color, geometry.viewport);
        return;
    }
    const float length = std::hypot(end.x - start.x, end.y - start.y);
    if (!std::isfinite(length) || length < 1e-4f)
        return;
    const auto at = [&](float distance) {
        const float t = distance / length;
        return Vec2{start.x + (end.x - start.x) * t, start.y + (end.y - start.y) * t};
    };
    for (float distance = 0; distance < length; distance += 16)
        line(batch, at(distance), at(std::min(distance + 8, length)), color, geometry.viewport);
}

void world_helper_box(QuadBatch& batch, const core::WorldStageOutputFrame& geometry,
                      const core::Mat4& world, Vec3 min, Vec3 max, Color color, bool dashed)
{
    if (min.z == max.z) {
        const std::array<Vec3, 4> corners{{{min.x, min.y, min.z},
                                           {max.x, min.y, min.z},
                                           {max.x, max.y, min.z},
                                           {min.x, max.y, min.z}}};
        for (std::size_t i = 0; i < corners.size(); ++i)
            world_helper_segment(batch, geometry, core::transform_point(world, corners[i]),
                                 core::transform_point(world, corners[(i + 1) % corners.size()]),
                                 color, dashed);
        return;
    }
    std::array<Vec3, 8> corners;
    for (int i = 0; i < 8; ++i)
        corners[i] = core::transform_point(
            world, {i & 1 ? max.x : min.x, i & 2 ? max.y : min.y, i & 4 ? max.z : min.z});
    for (int i = 0; i < 8; ++i)
        for (int bit : {1, 2, 4}) {
            const int j = i ^ bit;
            if (j > i && corners[i] != corners[j])
                world_helper_segment(batch, geometry, corners[i], corners[j], color, dashed);
        }
}

void world_node_helpers(QuadBatch& batch, const core::WorldStageOutputFrame& geometry,
                        const core::MountedStageNode& node, Color color)
{
    const auto pose = std::ranges::find(geometry.evaluated_nodes, node.occurrence,
                                        &core::EvaluatedStageNode::occurrence);
    if (pose == geometry.evaluated_nodes.end())
        return;
    const auto& world = pose->transform.world;
    const auto local_line = [&](Vec3 a, Vec3 b) {
        world_helper_segment(batch, geometry, core::transform_point(world, a),
                             core::transform_point(world, b), color);
    };
    bool has_helper = false;
    for (const auto& attachment : node.attachments) {
        const auto* camera = std::get_if<core::Camera>(&attachment);
        if (!camera)
            continue;
        const float aspect = geometry.viewport.width / geometry.viewport.height;
        if (const auto* perspective = std::get_if<core::Perspective3D>(&camera->projection)) {
            // Represent the actual lens angle with a compact pyramid rather
            // than filling the workspace with an arbitrarily distant far plane.
            const float depth =
                std::min(perspective->far_clip, std::max(1.f, perspective->near_clip * 2));
            const float h = depth * std::tan(perspective->vertical_fov_degrees * 0.00872664626f);
            const float w = h * aspect;
            const std::array<Vec3, 4> corners{
                {{-w, -h, -depth}, {w, -h, -depth}, {w, h, -depth}, {-w, h, -depth}}};
            for (std::size_t i = 0; i < corners.size(); ++i) {
                local_line({}, corners[i]);
                local_line(corners[i], corners[(i + 1) % corners.size()]);
            }
            local_line({-w * .25f, h, -depth}, {0, h * 1.25f, -depth});
            local_line({0, h * 1.25f, -depth}, {w * .25f, h, -depth});
            has_helper = true;
        } else if (const auto* ortho = std::get_if<core::Orthographic3D>(&camera->projection)) {
            const float h = ortho->vertical_size / 2, w = h * aspect;
            world_helper_box(batch, geometry, world, {-w, -h, -ortho->far_clip},
                             {w, h, -ortho->near_clip}, color, false);
            local_line({-w * .2f, 0, -ortho->near_clip}, {w * .2f, 0, -ortho->near_clip});
            local_line({0, -h * .2f, -ortho->near_clip}, {0, h * .2f, -ortho->near_clip});
            has_helper = true;
        }
    }
    // Render authoring geometry independently of gameplay input admission.
    // Non-interactive stacked outputs still show selected Input Regions.
    for (const auto& attachment : node.attachments) {
        auto shape = world_attachment_edit_geometry(attachment);
        if (!shape)
            continue;
        if (configured_generation) {
            if (const auto* region = std::get_if<core::InputRegion>(&attachment))
                *shape = overlay.displayed_attachment_geometry(
                    node.occurrence, {region->id, *shape}, *configured_generation);
            else
                *shape = overlay.displayed_attachment_geometry(
                    node.occurrence, {std::nullopt, *shape}, *configured_generation);
        }
        if (const auto* rect = std::get_if<Rect>(&*shape))
            world_helper_box(batch, geometry, world, {rect->x, rect->y, 0},
                             {rect->x + rect->width, rect->y + rect->height, 0}, color, true);
        else {
            const auto& box = std::get<core::InputBox>(*shape);
            world_helper_box(batch, geometry, world, box.minimum, box.maximum, color, true);
        }
        has_helper = true;
    }
    if (has_helper || std::ranges::any_of(geometry.draws, [&](const auto& draw) {
            return draw.node == node.occurrence;
        }))
        return;
    // Empty groups get an authored local-frame triad and a compact diamond.
    constexpr float size = .2f;
    local_line({}, {size, 0, 0});
    local_line({}, {0, size, 0});
    local_line({}, {0, 0, size});
    const std::array<Vec3, 4> diamond{
        {{size / 2, 0, 0}, {0, size / 2, 0}, {-size / 2, 0, 0}, {0, -size / 2, 0}}};
    for (std::size_t i = 0; i < diamond.size(); ++i)
        local_line(diamond[i], diamond[(i + 1) % diamond.size()]);
}

std::vector<EditorWorldOverlayOutput> world_overlay(const RealizedStageFrame& frame)
{
    std::vector<EditorWorldOverlayOutput> result;
    if (!frame.snapshot)
        return result;
    for (const auto& output : frame.outputs) {
        if (output.surface || !output.world)
            continue;
        const auto stage = std::ranges::find_if(
            frame.snapshot->stages, [&](const auto& s) { return s.key == output.geometry.stage; });
        if (stage == frame.snapshot->stages.end())
            continue;
        EditorWorldOverlayOutput overlay_output{output.world->pass.target->surface, {}};
        const auto& style = current_viewport_style().selection;
        overlay_output.selection_style = style;
        if (show_grid)
            overlay_output.grid_camera = output.world->geometry.matrices;
        std::vector<core::StageOccurrenceId> selection;
        for (const auto& entry : stage->nodes)
            if (selected(entry))
                selection.push_back(entry.occurrence);
        if (style.mode != EditorSelectionStyle::Silhouette)
            for (const auto& box :
                 world_selection_bounds(*stage, output.world->geometry, selection)) {
                const auto node =
                    std::ranges::find(stage->nodes, box.root, &core::MountedStageNode::occurrence);
                if (node == stage->nodes.end())
                    continue;
                const bool read_only = !overlay.writable(*stage, *node);
                auto color = read_only ? style.read_only : style.editable;
                color.a = style.mode == EditorSelectionStyle::Both ? .55f : .9f;
                for (const auto& edge : box.edges) {
                    overlay_output.bounds.push_back({edge[0], edge[1], read_only});
                    world_helper_segment(overlay_output.fallback, output.world->geometry, edge[0],
                                         edge[1], color, true);
                }
            }
        for (const auto& entry : stage->nodes) {
            const bool is_selected = selected(entry);
            const bool is_hovered = hovered_node && *hovered_node == entry.key;
            if (!is_selected && !is_hovered)
                continue;
            const bool writable = overlay.writable(*stage, entry);
            const bool silhouette_selected =
                is_selected && style.mode != EditorSelectionStyle::Bounds;
            if (silhouette_selected || is_hovered)
                overlay_output.targets.push_back(
                    {entry.occurrence, silhouette_selected, is_hovered, !writable});
            if (is_selected && style.mode != EditorSelectionStyle::Silhouette &&
                !overlay_output.bounds.empty())
                continue;
            auto color = writable ? style.editable : style.read_only;
            color.a = is_selected ? 1.f : .45f;
            for (const auto& draw : output.world->geometry.draws) {
                if (draw.node != entry.occurrence)
                    continue;
                Vec3 min, max;
                if (const auto* rect = std::get_if<Rect>(&draw.shape)) {
                    min = {rect->x, rect->y, 0};
                    max = {rect->x + rect->width, rect->y + rect->height, 0};
                } else {
                    const auto& box = std::get<core::InputBox>(draw.shape);
                    min = box.minimum;
                    max = box.maximum;
                }
                world_helper_box(overlay_output.fallback, output.world->geometry, draw.world, min,
                                 max, color, false);
            }
        }
        if (!overlay_output.targets.empty() || !overlay_output.bounds.empty() ||
            overlay_output.grid_camera)
            result.push_back(std::move(overlay_output));
    }
    return result;
}

bool rects_overlap(Rect a, Rect b)
{
    return a.x < b.x + b.width && a.x + a.width > b.x && a.y < b.y + b.height &&
           a.y + a.height > b.y;
}

bool output_overlapped_by_later(const RealizedStageFrame& frame, std::size_t index)
{
    const auto viewport = frame.outputs[index].geometry.viewport;
    for (std::size_t j = index + 1; j < frame.outputs.size(); ++j)
        if (!frame.outputs[j].surface &&
            rects_overlap(viewport, frame.outputs[j].geometry.viewport))
            return true;
    return false;
}

ViewportPickOutput make_pick_output(const RealizedStageFrame& frame,
                                    const RealizedStageOutput& output, bool include_markers)
{
    return {output.geometry,
            output.world ? &output.world->geometry : nullptr,
            static_cast<bool>(output.surface),
            include_markers,
            [&frame, &output](auto node, auto attachment, Vec2 uv) {
                return sample_stage_draw_alpha(frame, output, {node, attachment}, uv);
            },
            [&output](auto node, auto attachment) {
                if (!output.world)
                    return false;
                const auto& draws = output.world->geometry.draws;
                const auto draw = std::ranges::find_if(draws, [&](const auto& item) {
                    return item.node == node && item.attachment_index == attachment;
                });
                const auto& commands =
                    std::get<WorldMeshBatch>(output.world->pass.content).commands;
                const auto i = static_cast<std::size_t>(draw - draws.begin());
                return i < commands.size() && commands[i].transparent;
            }};
}

std::vector<EditorGizmoDraw> gizmo_overlay(const RealizedStageFrame& frame)
{
    std::vector<EditorGizmoDraw> draws;
    if (!frame.snapshot)
        return draws;
    for (std::size_t i = 0; i < frame.outputs.size(); ++i) {
        const auto& output = frame.outputs[i];
        if (output.surface || !output.world)
            continue;
        const auto stage = std::ranges::find_if(
            frame.snapshot->stages, [&](const auto& s) { return s.key == output.geometry.stage; });
        if (stage == frame.snapshot->stages.end())
            continue;
        auto handles = selected_world_gizmo(*stage, output, frame.ambient_samples.eval);
        if (handles.empty())
            continue;
        const auto projection =
            world_gizmo_projection(output.world->geometry, *handles.front().projection_pivot);
        if (!projection)
            continue;
        EditorGizmoDraw draw{
            output.geometry.viewport, projection->matrices, {}, {output.geometry.viewport}};
        if (output_overlapped_by_later(frame, i))
            draw.overlapped_world_surface = output.world->pass.target->surface;
        // LEQUAL plus sequential submission: lower-priority geometry first,
        // then the preferred handle wins equal-depth fragments.
        std::ranges::reverse(handles);
        std::stable_sort(handles.begin(), handles.end(),
                         [](const auto& a, const auto& b) { return a.priority > b.priority; });
        for (auto& handle : handles) {
            if (gizmo_hover && !overlay.dragging() && gizmo_hover->stage == stage->key &&
                gizmo_hover->camera == output.geometry.camera &&
                gizmo_hover->operation.tool == handle.operation.tool &&
                gizmo_hover->operation.axis == handle.operation.axis)
                for (auto& vertex : handle.mesh.vertices)
                    vertex.color = {1, .87f, .35f, vertex.color.a};
            draw.meshes.push_back(std::move(handle.mesh));
        }
        if (auto sweep = overlay.rotation_sweep(output.world->geometry))
            draw.meshes.push_back(std::move(*sweep));
        draws.push_back(std::move(draw));
    }
    return draws;
}

QuadBatch selection_overlay_for_output(const RealizedStageFrame& frame, std::size_t index);

EditorWorldOverlayFrame world_overlay_frame(const RealizedStageFrame& frame)
{
    std::vector<std::pair<std::size_t, QuadBatch>> overlapped_2d;
    for (std::size_t i = 0; i < frame.outputs.size(); ++i) {
        if (frame.outputs[i].surface || !output_overlapped_by_later(frame, i))
            continue;
        auto batch = selection_overlay_for_output(frame, i);
        if (!batch.commands().empty())
            overlapped_2d.emplace_back(i, std::move(batch));
    }
    return {world_overlay(frame), gizmo_overlay(frame), std::move(overlapped_2d)};
}

std::optional<Vec2> group_center(const core::MountedStage& stage, const RealizedStageOutput& output)
{
    if (output.world || selected_addresses.size() < 2)
        return std::nullopt;
    Vec2 center{};
    std::size_t count = 0;
    for (const auto& node : stage.nodes) {
        if (!selected(node))
            continue;
        if (!overlay.writable(stage, node) || !overlay.can_transform(stage, node, {EditTool::Move}))
            return std::nullopt;
        if (node.parent) {
            const auto parent =
                std::ranges::find_if(output.geometry.evaluated_nodes, [&](const auto& pose) {
                    return pose.occurrence == *node.parent;
                });
            if (parent == output.geometry.evaluated_nodes.end() ||
                !core::inverse_affine(parent->transform.world))
                return std::nullopt;
        }
        const auto p = node_handle(stage, output, node);
        if (!p)
            return std::nullopt;
        center.x += p->x;
        center.y += p->y;
        ++count;
    }
    if (count != selected_addresses.size())
        return std::nullopt;
    return Vec2{center.x / count, center.y / count};
}

bool near_point(Vec2 a, Vec2 b, float radius) { return std::hypot(a.x - b.x, a.y - b.y) < radius; }

std::vector<AxisHandle> group_axis_handles(const RealizedStageOutput& output, Vec2 center)
{
    const auto view =
        core::canvas_view_matrix(output.geometry.projection, output.geometry.camera_world,
                                 output.geometry.viewport, 0, true);
    if (!view)
        return {};
    std::vector<AxisHandle> handles;
    const float radius =
        canvas_size(42, EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine));
    for (const auto axis : {EditAxis::X, EditAxis::Y}) {
        const auto direction =
            core::transform_vector(*view, axis == EditAxis::X ? Vec3{1, 0, 0} : Vec3{0, 1, 0});
        const auto magnitude = std::hypot(direction.x, direction.y);
        if (!std::isfinite(magnitude) || magnitude < 1e-4f)
            continue;
        handles.push_back({axis,
                           {center.x + direction.x * radius / magnitude,
                            center.y + direction.y * radius / magnitude},
                           axis == EditAxis::X ? Color{1, .3f, .3f, 1} : Color{.3f, 1, .4f, 1}});
    }
    return handles;
}

void handle_square(QuadBatch& batch, Vec2 point, float size, Color color, Rect viewport)
{
    if (viewport.contains(point))
        batch.draw_colored_quad({point.x - size / 2, point.y - size / 2, size, size},
                                canvas_gizmo_color(color));
}

void draw_canvas_resize_handle(QuadBatch& batch, Vec2 point, float ui, Rect viewport)
{
    if (!viewport.contains(point))
        return;
    const float half = canvas_resize_handle_size(ui) * .5f;
    const float border = ui;
    const bool hovered =
        hover_point && near_point(*hover_point, point, canvas_resize_pick_radius(ui));
    const Color dark = canvas_gizmo_color({.055f, .065f, .08f, 1});
    const Color fill = canvas_gizmo_color(hovered ? current_viewport_style(false).selection.editable
                                                  : Color{.96f, .97f, 1.f, 1.f});
    const auto rect = [&](float left, float top, float right, float bottom, Color color) {
        left = std::max(left, viewport.x);
        right = std::min(right, viewport.x + viewport.width);
        top = std::max(top, viewport.y);
        bottom = std::min(bottom, viewport.y + viewport.height);
        if (right > left && bottom > top)
            batch.draw_colored_quad({left, top, right - left, bottom - top}, color);
    };
    const float l = point.x - half, r = point.x + half;
    const float t = point.y - half, b = point.y + half;
    // Disjoint border strips avoid blending the dark frame through the fill.
    rect(l, t, r, t + border, dark);
    rect(l, b - border, r, b, dark);
    rect(l, t + border, l + border, b - border, dark);
    rect(r - border, t + border, r, b - border, dark);
    rect(l + border, t + border, r - border, b - border, fill);
}

Color hovered_color(Color color, Vec2 point, float radius)
{
    return hover_point && near_point(*hover_point, point, radius) ? Color{1, 1, 1, 1} : color;
}

// Draw the same circular/annular regions admitted by the Canvas picker.
// Clip scanline spans so the diagnostic never escapes its output.
void canvas_hit_region(QuadBatch& batch, Vec2 center, float outer, float inner, float ui,
                       float opacity, Rect viewport)
{
    if (opacity <= 0 || ui <= 0 || outer <= 0)
        return;
    const Color ink{.2f, 1, .35f, .2f * opacity};
    const auto span = [&](float left, float right, float top, float height) {
        left = std::max(left, viewport.x);
        right = std::min(right, viewport.x + viewport.width);
        if (right > left && height > 0)
            batch.draw_colored_quad({left, top, right - left, height}, ink);
    };
    const auto bottom = std::min(center.y + outer, viewport.y + viewport.height);
    for (float top = std::max(center.y - outer, viewport.y); top < bottom; top += ui) {
        const float height = std::min(ui, bottom - top);
        const float dy = top + height * .5f - center.y;
        const float x = std::sqrt(std::max(0.f, outer * outer - dy * dy));
        if (std::abs(dy) < inner) {
            const float hole = std::sqrt(inner * inner - dy * dy);
            span(center.x - x, center.x - hole, top, height);
            span(center.x + hole, center.x + x, top, height);
        } else {
            span(center.x - x, center.x + x, top, height);
        }
    }
}

QuadBatch selection_overlay_for_output(const RealizedStageFrame& frame, std::size_t index)
{
    QuadBatch batch;
    if (!frame.snapshot || index >= frame.outputs.size())
        return batch;
    const auto& output = frame.outputs[index];
    if (output.surface)
        return batch;
    const auto stage = std::ranges::find_if(
        frame.snapshot->stages, [&](const auto& s) { return s.key == output.geometry.stage; });
    if (stage == frame.snapshot->stages.end())
        return batch;
    const auto ui =
        output.world ? 1.f : EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
    const float diagnostic = hit_region_opacity();
    if (output.world && diagnostic > 0) {
        const auto handles = selected_world_gizmo(*stage, output, frame.ambient_samples.eval);
        const Rect clip = output.geometry.viewport;
        for (const auto& handle : handles) {
            Color color = handle.enabled ? Color{.2f, 1, .35f, .25f} : Color{.7f, .7f, .7f, .15f};
            color.a *= diagnostic;
            const auto reference_per_logical =
                EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
            for (const auto span :
                 world_gizmo_hit_regions(handle, output.world->geometry, reference_per_logical)) {
                const auto left = std::max(span.x, clip.x);
                const auto right = std::min(span.x + span.width, clip.x + clip.width);
                const auto top = std::max(span.y, clip.y);
                const auto bottom = std::min(span.y + span.height, clip.y + clip.height);
                if (right > left && bottom > top)
                    batch.draw_colored_quad({left, top, right - left, bottom - top}, color);
            }
        }
    }
    std::vector<Vec2> resize_markers;
    std::set<core::StageOccurrenceId> visible_sprites;
    for (const auto& draw : output.geometry.sprites)
        if (draw.visual.base_visible)
            visible_sprites.insert(draw.node);
    for (const auto& entry : stage->nodes) {
        const auto* node = &entry;
        const bool is_selected = selected(entry);
        const bool is_hovered = output.world && hovered_node && *hovered_node == entry.key;
        const auto viewport = output.geometry.viewport;
        const bool has_sprite = visible_sprites.contains(entry.occurrence);
        const bool marker = !output.world && entry.canvas_bounds &&
                            (!has_sprite || entry.authoring_layout_placeholder) &&
                            core::stage_node_visible(*stage, entry);
        if (!is_selected && !is_hovered && !marker)
            continue;
        const bool writable = overlay.writable(*stage, *node);
        const bool transformable =
            is_selected && overlay.can_transform(*stage, *node,
                                                 !output.world && effective_pivot_edit()
                                                     ? compensated_pivot_operation()
                                                     : effective_operation(),
                                                 &frame.ambient_samples.eval);
        Color color = !is_selected && !is_hovered
                          ? (entry.authoring_layout_placeholder ? Color{.75f, .55f, 1, .9f}
                                                                : Color{.65f, .65f, .7f, .7f})
                      : writable || (!output.world && transformable)
                          ? Color{.25f, .8f, 1, is_selected ? 1.f : .45f}
                          : Color{1, .72f, .2f, is_selected ? 1.f : .45f};
        if (output.world || is_selected || is_hovered) {
            const auto& style = current_viewport_style(static_cast<bool>(output.world)).selection;
            color = writable || (!output.world && transformable) ? style.editable : style.read_only;
            color.a = is_selected ? 1.f : .45f;
        }
        if (const auto authored_bounds = editable_canvas_bounds(entry);
            !output.world && authored_bounds) {
            const auto bounds =
                configured_generation
                    ? overlay.displayed_bounds(entry.occurrence, *configured_generation)
                          .value_or(*authored_bounds)
                    : *authored_bounds;
            if (const auto outline = project_canvas_bounds(output.geometry, entry, bounds)) {
                if (is_selected || is_hovered)
                    canvas_selection_outline(batch, *outline, color, viewport,
                                             current_viewport_style(false).selection.outline_width *
                                                 ui);
                else
                    for (std::size_t i = 0; i < outline->size(); ++i)
                        line(batch, (*outline)[i], (*outline)[(i + 1) % outline->size()], color,
                             viewport, ui);
                if (entry.authoring_layout_placeholder) {
                    // Crossed purple frame: a Layout placement is an
                    // authoring marker, not another rendered sprite.
                    const Color placeholder{.75f, .55f, 1, .55f};
                    line(batch, (*outline)[0], (*outline)[2], placeholder, viewport);
                    line(batch, (*outline)[1], (*outline)[3], placeholder, viewport);
                }
                if (is_selected && writable && selected_addresses.size() == 1 &&
                    (selected_operation.tool == EditTool::Move ||
                     selected_operation.tool == EditTool::Select) &&
                    !pivot_edit && canvas_resize_basis(output.geometry, entry)) {
                    for (const auto& handle : canvas_resize_handles(*outline)) {
                        canvas_hit_region(batch, handle.point, canvas_resize_pick_radius(ui), 0, ui,
                                          diagnostic, viewport);
                        resize_markers.push_back(handle.point);
                    }
                    if (overlay.can_transform(*stage, *node, {EditTool::Rotate, EditAxis::Z},
                                              &frame.ambient_samples.eval))
                        for (const auto point :
                             canvas_rotation_handles(*outline, canvas_size(18, ui))) {
                            canvas_hit_region(batch, point, canvas_pick_radius(8, ui), 0, ui,
                                              diagnostic, viewport);
                            if (hover_point &&
                                near_point(*hover_point, point, canvas_pick_radius(8, ui)))
                                handle_square(batch, point, canvas_thickness(5, ui), {1, 1, 1, 1},
                                              viewport);
                        }
                }
            }
        }
        if (!is_selected && !is_hovered)
            continue;
        if (output.world) {
            const auto& geometry = output.world->geometry;
            if (is_selected && writable && selected_addresses.size() == 1 &&
                (selected_operation.tool == EditTool::Move ||
                 selected_operation.tool == EditTool::Select)) {
                if (configured_generation) {
                    const auto logical =
                        EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
                    for (const auto& handle :
                         overlay.attachment_handles(geometry, entry, *configured_generation))
                        handle_square(batch, handle.point, 7 * logical,
                                      hovered_color(color, handle.point, 8 * logical), viewport);
                }
                if (const auto bounds = editable_canvas_bounds(entry)) {
                    const auto current =
                        configured_generation
                            ? overlay.displayed_bounds(entry.occurrence, *configured_generation)
                                  .value_or(*bounds)
                            : *bounds;
                    if (const auto outline =
                            project_world_text_bounds(geometry, entry.occurrence, current)) {
                        const auto reference_per_logical =
                            EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
                        canvas_selection_outline(
                            batch, *outline, color, viewport,
                            current_viewport_style(true).selection.outline_width *
                                reference_per_logical);
                        for (const auto& handle : canvas_resize_handles(*outline))
                            handle_square(
                                batch, handle.point, 7 * reference_per_logical,
                                hovered_color(color, handle.point, 8 * reference_per_logical),
                                viewport);
                    }
                }
            }
            if (is_selected)
                world_node_helpers(batch, geometry, *node, color);
        } else
            for (const auto& draw : output.geometry.sprites) {
                if (draw.node != node->occurrence)
                    continue;
                canvas_selection_outline(batch, draw.corners, color, viewport,
                                         current_viewport_style(false).selection.outline_width *
                                             ui);
            }
        if (!is_selected)
            continue;
        if (const auto center = node_handle(*stage, output, *node);
            center && viewport.contains(*center)) {
            if (!output.world && selected_addresses.size() > 1)
                continue;
            const Color pivot_color =
                !output.world && !pivot_edit ? Color{color.r, color.g, color.b, .55f} : color;
            const auto pivot_extent = output.world ? 12 * ui : canvas_size(12, ui);
            const auto pivot_ink = output.world ? pivot_color : canvas_gizmo_color(pivot_color);
            line(batch, {center->x - pivot_extent, center->y},
                 {center->x + pivot_extent, center->y}, pivot_ink, viewport,
                 output.world ? 1.5f : canvas_thickness(1, ui));
            line(batch, {center->x, center->y - pivot_extent},
                 {center->x, center->y + pivot_extent}, pivot_ink, viewport,
                 output.world ? 1.5f : canvas_thickness(1, ui));
            if (!output.world && selected_addresses.size() == 1) {
                if (pivot_edit) {
                    if (transformable) {
                        canvas_hit_region(batch, *center, canvas_pick_radius(12, ui), 0, ui,
                                          diagnostic, viewport);
                        handle_square(batch, *center, canvas_thickness(7, ui),
                                      hovered_color(color, *center, canvas_pick_radius(12, ui)),
                                      viewport);
                    }
                    continue;
                }
                if (!transformable)
                    continue;
                canvas_hit_region(batch, *center, canvas_pick_radius(12, ui), 0, ui, diagnostic,
                                  viewport);
                handle_square(batch, *center, canvas_thickness(5, ui), pivot_color, viewport);
                for (const auto& handle :
                     axis_handles(output, *node, *center, selected_operation)) {
                    if (!overlay.can_transform(*stage, *node,
                                               {selected_operation.tool == EditTool::Select
                                                    ? EditTool::Move
                                                    : selected_operation.tool,
                                                handle.axis},
                                               &frame.ambient_samples.eval))
                        continue;
                    if (selected_operation.tool == EditTool::Rotate) {
                        // Rotation ring in screen space, with the axis-specific grab handle.
                        const auto radius = canvas_size(42, ui);
                        const auto padding = canvas_pick_radius(8, ui);
                        canvas_hit_region(batch, *center, radius + padding,
                                          std::max(0.f, radius - padding), ui, diagnostic,
                                          viewport);
                        for (int i = 0; i < 24; ++i) {
                            const auto a = i * 6.2831853f / 24, b = (i + 1) * 6.2831853f / 24;
                            const Color ring{handle.color.r, handle.color.g, handle.color.b, .45f};
                            line(batch,
                                 {center->x + canvas_size(42, ui) * std::cos(a),
                                  center->y + canvas_size(42, ui) * std::sin(a)},
                                 {center->x + canvas_size(42, ui) * std::cos(b),
                                  center->y + canvas_size(42, ui) * std::sin(b)},
                                 canvas_gizmo_color(ring), viewport, canvas_thickness(1, ui));
                        }
                    } else
                        line(batch, *center, handle.tip, canvas_gizmo_color(handle.color), viewport,
                             canvas_thickness(1, ui));
                    canvas_hit_region(batch, handle.tip, canvas_pick_radius(10, ui), 0, ui,
                                      diagnostic, viewport);
                    handle_square(
                        batch, handle.tip, canvas_thickness(9, ui),
                        hovered_color(handle.color, handle.tip, canvas_pick_radius(10, ui)),
                        viewport);
                }
            }
        }
    }
    for (const auto point : resize_markers)
        draw_canvas_resize_handle(batch, point, ui, output.geometry.viewport);
    if (const auto center = group_center(*stage, output); center) {
        const Color group_color = current_viewport_style(false).selection.editable;
        canvas_hit_region(batch, *center, canvas_pick_radius(12, ui), 0, ui, diagnostic,
                          output.geometry.viewport);
        handle_square(batch, *center, canvas_thickness(9, ui), group_color,
                      output.geometry.viewport);
        for (const auto& handle : group_axis_handles(output, *center)) {
            canvas_hit_region(batch, handle.tip, canvas_pick_radius(10, ui), 0, ui, diagnostic,
                              output.geometry.viewport);
            line(batch, *center, handle.tip, canvas_gizmo_color(handle.color),
                 output.geometry.viewport, canvas_thickness(1, ui));
            handle_square(batch, handle.tip, canvas_thickness(9, ui),
                          hovered_color(handle.color, handle.tip, canvas_pick_radius(10, ui)),
                          output.geometry.viewport);
        }
    }
    if (!output.world) {
        if (const auto arc = overlay.canvas_rotation_arc();
            arc && output.geometry.camera == arc->camera &&
            std::ranges::any_of(stage->nodes, [&](const auto& node) {
                return node.occurrence == arc->occurrence;
            })) {
            const float start =
                std::atan2(arc->start.y - arc->center.y, arc->start.x - arc->center.x);
            const float sweep = std::fmod(arc->radians, 2 * std::numbers::pi_v<float>);
            const auto radius = canvas_size(42, ui);
            const auto point = [&](float a) {
                return Vec2{arc->center.x + radius * std::cos(a),
                            arc->center.y + radius * std::sin(a)};
            };
            const Color color = canvas_gizmo_color({1, .8f, .25f, 1});
            for (int i = 0; i < 48; ++i)
                line(batch, point(start + sweep * i / 48), point(start + sweep * (i + 1) / 48),
                     color, output.geometry.viewport, canvas_thickness(1.5f, ui));
            line(batch, arc->center, point(start), color, output.geometry.viewport, ui);
            line(batch, arc->center, point(start + sweep), color, output.geometry.viewport, ui);
        }
    }
    return batch;
}

QuadBatch selection_overlay(const RealizedStageFrame& frame)
{
    QuadBatch batch;
    if (!frame.snapshot)
        return batch;
    for (std::size_t i = 0; i < frame.outputs.size(); ++i) {
        const auto& output = frame.outputs[i];
        if (output.surface)
            continue;
        if (!output_overlapped_by_later(frame, i)) {
            auto part = selection_overlay_for_output(frame, i);
            for (auto& command : part.commands())
                batch.draw(command);
        }
        if (marquee && marquee->stage == output.geometry.stage &&
            marquee->camera == output.geometry.camera) {
            const auto a = marquee->start, b = marquee->end;
            const std::array<Vec2, 4> corners{{a, {b.x, a.y}, b, {a.x, b.y}}};
            for (std::size_t j = 0; j < corners.size(); ++j)
                line(batch, corners[j], corners[(j + 1) % corners.size()], {.25f, .8f, 1, 1},
                     output.geometry.viewport);
        }
    }
    return batch;
}

bool apply_workspace(std::uint64_t current)
{
    if (!g_engine)
        return false;
    return EngineTooling::set_focused_stage_samples(
        *g_engine, current, overlay.displayed_samples(current), workspace_views,
        overlay.displayed_bounds_samples(current));
}

// An edited node can be a Camera or its ancestor. Keep all visible workspace
// lenses fixed at their current poses throughout the transaction so moving the
// authored camera cannot feed back into the pointer-to-world transform.
void preserve_workspace_views(const RealizedStageFrame& frame)
{
    for (const auto& output : frame.outputs) {
        if (output.surface)
            continue;
        workspace_views.try_emplace(
            output.geometry.camera,
            output.world ? core::StageViewOverride{output.world->geometry.projection,
                                                   output.world->geometry.camera_world}
                         : core::StageViewOverride{output.geometry.projection,
                                                   output.geometry.camera_world});
    }
}

void cancel(bool clear_released = false)
{
    workspace_zoom.reset();
    hovered_node.reset();
    gizmo_hover.reset();
    hover_point.reset();
    marquee.reset();
    active_group = false;
    if (clear_released)
        overlay.clear();
    else
        overlay.cancel();
    generation.reset();
    if (g_engine) {
        const auto view = EngineTooling::focused_stage_view(*g_engine);
        if (view && view->project_instance_id == workspace_project &&
            view->record_id == workspace_record && view->composition_owner == composition_owner) {
            if (configured_generation != view->generation)
                workspace_views = EngineTooling::focused_stage_workspace_views(*g_engine);
            if (!workspace_views.empty() || !overlay.displayed_samples(view->generation).empty() ||
                !overlay.displayed_bounds_samples(view->generation).empty())
                (void)apply_workspace(view->generation);
            else
                EngineTooling::clear_focused_stage_samples(*g_engine);
        } else {
            workspace_views.clear();
            EngineTooling::clear_focused_stage_samples(*g_engine);
        }
    }
}

nlohmann::json sample_value(const core::TransformOverride& sample)
{
    const auto vec = [](Vec3 value) { return nlohmann::json::array({value.x, value.y, value.z}); };
    nlohmann::json result = nlohmann::json::object();
    if (sample.position)
        result["position"] = vec(*sample.position);
    if (sample.rotation)
        result["rotationDeg"] = vec(authored_euler(*sample.rotation));
    if (sample.scale)
        result["scale"] = vec(*sample.scale);
    if (sample.pivot)
        result["pivot"] = vec(*sample.pivot);
    return result;
}

const char* sample_json(const core::TransformOverride& sample)
{
    result_json = sample_value(sample).dump();
    return result_json.c_str();
}

const char* group_json(const std::vector<ViewportEditOverlay::GroupSample>& samples)
{
    if (samples.empty())
        return "";
    nlohmann::json transforms = nlohmann::json::array();
    for (const auto& sample : samples) {
        nlohmann::json path = nlohmann::json::array();
        for (const auto& id : sample.source.path)
            path.push_back(id.text());
        transforms.push_back(
            {{"nodePath", std::move(path)}, {"transform", sample_value(sample.transform)}});
    }
    result_json = nlohmann::json{{"kind", "group"}, {"transforms", std::move(transforms)}}.dump();
    return result_json.c_str();
}

const char* bounds_json(const ViewportEditOverlay::BoundsSample& sample)
{
    if (const auto& attachment = sample.attachment) {
        nlohmann::json geometry;
        if (const auto* box = std::get_if<core::InputBox>(&attachment->geometry)) {
            geometry = {{"kind", "input-box"},
                        {"regionId", attachment->region->text()},
                        {"minimum", {box->minimum.x, box->minimum.y, box->minimum.z}},
                        {"maximum", {box->maximum.x, box->maximum.y, box->maximum.z}}};
        } else {
            const auto r = std::get<Rect>(attachment->geometry);
            geometry = {
                {"kind", "drop-plane"},
                {"bounds", {{"x", r.x}, {"y", r.y}, {"width", r.width}, {"height", r.height}}}};
        }
        result_json =
            nlohmann::json{{"kind", "attachment"}, {"geometry", std::move(geometry)}}.dump();
        return result_json.c_str();
    }
    const auto b = sample.bounds;
    result_json =
        nlohmann::json{
            {"kind", "bounds"},
            {"bounds", {{"x", b.x}, {"y", b.y}, {"width", b.width}, {"height", b.height}}}}
            .dump();
    return result_json.c_str();
}

bool update(float x, float y, unsigned modifiers)
{
    if (!g_engine || !generation || !overlay.dragging())
        return false;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y}, true);
    if (!view || !point || view->generation != *generation ||
        !overlay.update(*point, *generation,
                        {(modifiers & 1u) != 0, (modifiers & 2u) != 0, (modifiers & 4u) != 0}) ||
        !apply_workspace(*generation)) {
        cancel();
        return false;
    }
    return true;
}
} // namespace

void stop_workspace_zoom() { workspace_zoom.reset(); }

void advance_workspace_zoom()
{
    if (!workspace_zoom || !g_engine)
        return;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    auto& zoom = *workspace_zoom;
    if (!view || configured_generation != view->generation || zoom.generation != view->generation ||
        overlay.dragging() || marquee) {
        workspace_zoom.reset();
        return;
    }
    const auto& frame = view->frame;
    if (!frame || std::ranges::none_of(frame->outputs, [&](const auto& output) {
            const auto rect = output.geometry.viewport;
            return !output.surface && output.geometry.camera == zoom.camera &&
                   rect.x == zoom.viewport.x && rect.y == zoom.viewport.y &&
                   rect.width == zoom.viewport.width && rect.height == zoom.viewport.height;
        })) {
        workspace_zoom.reset();
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::microseconds>(now - zoom.last_sample);
    zoom.last_sample = now;
    // Host deactivation explicitly cancels the burst; clamp a long active
    // frame rather than dropping accumulated wheel input or jumping.
    const auto step = zoom.motion.advance(std::min(elapsed, std::chrono::microseconds{100000}));
    auto existing = workspace_views.find(zoom.camera);
    if (!step || existing == workspace_views.end()) {
        workspace_zoom.reset();
        return;
    }
    if (*step != 0.) {
        auto candidate = existing->second;
        // Preserve the accumulated input even when a frame spans more than
        // the existing navigation solver's maximum logarithmic increment.
        double remaining = *step;
        while (std::abs(remaining) > 1e-8) {
            const auto part = std::clamp(remaining, -2., 2.);
            if (!navigate_workspace(candidate, zoom.viewport, WorkspaceCameraAction::Zoom,
                                    {0, 0, static_cast<float>(part)}, zoom.orbit_target,
                                    zoom.anchor)) {
                workspace_zoom.reset();
                return;
            }
            remaining -= part;
        }
        if (candidate.projection != existing->second.projection ||
            candidate.world != existing->second.world) {
            existing->second = std::move(candidate);
            if (!apply_workspace(view->generation)) {
                workspace_zoom.reset();
                return;
            }
        }
    }
    if (zoom.motion.settled())
        workspace_zoom.reset();
}

} // namespace noveltea::editor_preview

using namespace noveltea;
using namespace noveltea::editor_preview;

extern "C" {

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_style(const char* style_json, int show_regions)
{
    if (!g_engine || show_regions < 0 || show_regions > 2)
        return 0;
    if (!style_json)
        return 0;
    const auto json = nlohmann::json::parse(style_json, nullptr, false);
    if (!json.is_object() || json.size() != 2 || !json.contains("world") ||
        !json.contains("canvas"))
        return 0;
    const auto world = parse_world_style(json["world"]);
    const auto canvas = parse_world_style(json["canvas"]);
    if (!world || !canvas)
        return 0;
    pending_viewport_styles = ViewportStyles{*world, *canvas};
    set_hit_region_visibility(show_regions);
    (void)current_viewport_style();
    return 1;
}

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_configure(const char* project, const char* record,
                                                          const char* revision,
                                                          const char* selection, const char* tool,
                                                          const char* axis, const char* lease,
                                                          const char* orientation, int grid_enabled,
                                                          int pivot, const char* snap_json)
{
    if (!g_engine)
        return 0;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    if (!project || !*project) {
        workspace_zoom.reset();
        if (configured_generation) {
            retained_workspace.reset();
            if (view && view->project_instance_id == workspace_project &&
                view->record_id == workspace_record && view->composition_owner == composition_owner)
                retained_workspace = RetainedWorkspace{
                    workspace_project, workspace_record, composition_owner, view->generation,
                    EngineTooling::focused_stage_workspace_views(*g_engine)};
        }
        (void)overlay.set_snap_config(std::nullopt);
        composition_owner.reset();
        overlay.set_composition_owner(std::nullopt);
        hovered_node.reset();
        show_grid = true;
        set_hit_region_visibility(0);
        overlay.clear();
        marquee.reset();
        active_group = false;
        generation.reset();
        configured_generation.reset();
        select_addresses({});
        hover_point.reset();
        pivot_edit = false;
        workspace_views.clear();
        workspace_project.clear();
        workspace_record.clear();
        workspace_lease.clear();
        EngineTooling::clear_focused_stage_overlay(*g_engine);
        EngineTooling::clear_focused_stage_samples(*g_engine);
        return 1;
    }
    if (!view || !record || !revision || !lease || !*lease ||
        view->project_instance_id != project || view->record_id != record ||
        view->revision != revision)
        return 0;
    auto operation = parse_operation(tool, axis);
    if (!snap_json)
        return 0;
    const auto json = nlohmann::json::parse(snap_json, nullptr, false);
    std::optional<ViewportSnapConfig> snap;
    if (!json.is_null()) {
        if (!json.is_object() || json.size() != 4)
            return 0;
        const auto enabled = core::json_access::member_as<bool>(json, "enabled");
        const auto move = core::json_access::member_as<float>(json, "moveStep");
        const auto rotate = core::json_access::member_as<float>(json, "rotateStepDeg");
        const auto scale = core::json_access::member_as<float>(json, "scaleStep");
        if (!enabled || !move || !rotate || !scale)
            return 0;
        snap = ViewportSnapConfig{*enabled, *move, *rotate, *scale};
        if (!valid_snap_config(*snap))
            return 0;
    }
    const std::string_view o = orientation ? orientation : "world";
    if (!operation || (o != "local" && o != "world") || (grid_enabled != 0 && grid_enabled != 1) ||
        (pivot != 0 && pivot != 1) ||
        !parse_selection(selection, view->composition_owner.has_value()))
        return 0;
    operation->orientation = o == "local" ? EditOrientation::Local : EditOrientation::World;
    const bool same_root = workspace_project == project && workspace_record == record &&
                           composition_owner == view->composition_owner;
    const bool same_owner = same_root && workspace_lease == lease;
    core::StageViewOverrides retained_views;
    if (!same_owner && same_root)
        retained_views = EngineTooling::focused_stage_workspace_views(*g_engine);
    else if (!same_owner && retained_workspace && retained_workspace->project == project &&
             retained_workspace->record == record &&
             retained_workspace->composition == view->composition_owner &&
             retained_workspace->generation == view->generation)
        retained_views = std::move(retained_workspace->views);
    retained_workspace.reset();
    if (!same_owner) {
        overlay.clear();
        set_hit_region_visibility(0);
        workspace_views.clear();
        EngineTooling::clear_focused_stage_samples(*g_engine);
    } else if (configured_generation != view->generation) {
        // Normal publication uses rebase. A fallback configuration must never
        // retain samples whose occurrence identities failed to rebind.
        overlay.clear();
    }
    cancel();
    (void)overlay.set_snap_config(snap);
    hover_point.reset();
    pivot_edit = pivot != 0;
    selected_operation = *operation;
    composition_owner = view->composition_owner;
    overlay.set_composition_owner(composition_owner);
    show_grid = grid_enabled != 0;
    if (same_owner)
        workspace_views = EngineTooling::focused_stage_workspace_views(*g_engine);
    else
        workspace_views = std::move(retained_views);
    workspace_project = project;
    workspace_record = record;
    workspace_lease = lease;
    // Keep camera navigation across selection changes and transform commits
    // when the native Camera occurrence itself is still present.
    std::erase_if(workspace_views, [&](const auto& item) {
        return std::ranges::none_of(view->frame->outputs, [&](const auto& output) {
            return output.geometry.camera == item.first;
        });
    });
    configured_generation = view->generation;
    if (!workspace_views.empty() || !overlay.displayed_samples(view->generation).empty() ||
        !overlay.displayed_bounds_samples(view->generation).empty())
        (void)apply_workspace(view->generation);
    return EngineTooling::set_focused_stage_overlay(*g_engine, view->generation, workspace_lease,
                                                    selection_overlay, world_overlay_frame)
               ? 1
               : 0;
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_room_viewport_pick(const char* project,
                                                             const char* record,
                                                             const char* revision, float x, float y)
{
    if (!g_engine || !project || !record || !revision || !std::isfinite(x) || !std::isfinite(y))
        return "";
    const auto view = EngineTooling::focused_room_view(*g_engine);
    if (!view || view->project_instance_id != project || view->record_id != record ||
        view->revision != revision || !view->frame->snapshot)
        return "";
    const auto room = core::RoomId::create(record);
    if (!room)
        return "";
    // An empty explicit stack is selectable only as empty space. Reject an
    // implicit Room here until its separate semantic edit contract is admitted.
    const auto& frame = *view->frame;
    for (const auto& stage : frame.snapshot->stages) {
        const auto* owner = std::get_if<core::RoomPresentationOwner>(&stage.key.owner);
        if (!owner || owner->room != room.value())
            return "";
    }
    nlohmann::json result = nullptr;
    if (const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y})) {
        const Rect visible_viewport{0, 0, frame.viewport.width, frame.viewport.height};
        // Room-owned semantic targets (Hotspots, Anchors) take hit priority over
        // mounted Stage slots without granting external Stage edit authority.
        const auto owned_raw = EngineTooling::focused_room_owned_targets(*g_engine);
        std::vector<RoomOwnedTargetBounds> owned;
        owned.reserve(owned_raw.size());
        for (const auto& entry : owned_raw)
            owned.push_back({entry.target, entry.normalized_bounds, entry.priority});
        if (const auto overlay_hit = EngineTooling::focused_room_overlay_at(*g_engine, *point)) {
            result = {{"target", {{"kind", "overlay"}, {"id", overlay_hit->text()}}}};
        } else if (const auto owned_hit = pick_room_owned_target(owned, visible_viewport, *point)) {
            const char* kind =
                std::holds_alternative<core::HotspotId>(*owned_hit) ? "hotspot" : "anchor";
            const std::string id =
                std::visit([](const auto& value) { return value.text(); }, *owned_hit);
            result = {{"target", {{"kind", kind}, {"id", id}}}};
        } else {
            std::vector<ViewportPickOutput> outputs;
            const auto realized_outputs = EngineTooling::focused_room_pick_outputs(*g_engine);
            outputs.reserve(realized_outputs.size());
            for (const auto& output : realized_outputs)
                outputs.push_back(make_pick_output(frame, output, false));
            if (const auto hit = pick_room_mount(*frame.snapshot, outputs, visible_viewport, *point,
                                                 room.value())) {
                result = {{"slotId", hit->slot.text()}, {"stageId", hit->stage.text()}};
                if (hit->composition)
                    result["compositionId"] = hit->composition->text();
            }
        }
    }
    result_json = result.dump();
    return result_json.c_str();
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_room_viewport_semantics(const char* project,
                                                                  const char* record,
                                                                  const char* revision, float x0,
                                                                  float y0, float x1, float y1)
{
    if (!g_engine || !project || !record || !revision || !std::isfinite(x0) || !std::isfinite(y0) ||
        !std::isfinite(x1) || !std::isfinite(y1))
        return "";
    const auto view = EngineTooling::focused_room_view(*g_engine);
    if (!view || view->project_instance_id != project || view->record_id != record ||
        view->revision != revision || !view->frame->snapshot)
        return "";
    const auto* active_frame = EngineTooling::focused_room_edit_frame(*g_engine);
    const auto& frame = active_frame && active_frame->snapshot ? *active_frame : *view->frame;
    if (frame.snapshot->stages.size() != 1 || !std::holds_alternative<core::ShellPresentationOwner>(
                                                  frame.snapshot->stages.front().key.owner))
        return "";
    const auto& stage = frame.snapshot->stages.front();
    const auto& outputs = frame.outputs;
    const auto output = std::ranges::find_if(outputs, [&](const auto& value) {
        return !value.surface && !value.world && value.geometry.stage == stage.key;
    });
    if (output == outputs.end())
        return "";
    const auto start = EngineTooling::focused_stage_reference_point(*g_engine, {x0, y0});
    const auto end = EngineTooling::focused_stage_reference_point(*g_engine, {x1, y1}, true);
    nlohmann::json result = {{"candidates", nlohmann::json::array()},
                             {"point", nullptr},
                             {"delta", nullptr},
                             {"defaultIndex", nullptr}};
    if (start && end) {
        if (x0 == x1 && y0 == y1 && room_edit_lease &&
            room_edit_lease->generation == view->generation &&
            room_edit_lease->project == project && room_edit_lease->record == record &&
            room_edit_lease->revision == revision) {
            if (const auto outline = room_resize_outline(stage, output->geometry)) {
                constexpr std::array names{"nw", "ne", "se", "sw"};
                const float radius =
                    8 * EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
                for (std::size_t i = 0; i < outline->size(); ++i)
                    if (std::hypot((*outline)[i].x - start->x, (*outline)[i].y - start->y) <=
                        radius) {
                        result["resizeCorner"] = names[i];
                        break;
                    }
            }
        }
        const auto pick = make_pick_output(*view->frame, *output, true);
        const Rect selection{std::min(start->x, end->x), std::min(start->y, end->y),
                             std::abs(start->x - end->x), std::abs(start->y - end->y)};
        const auto overlay_hit = x0 == x1 && y0 == y1
                                     ? EngineTooling::focused_room_overlay_at(*g_engine, *start)
                                     : std::nullopt;
        auto hits = pick_room_semantics(stage, pick, selection, overlay_hit);
        // A speculative split's occupant has not acquired an authored
        // placement marker yet. Do not redirect its hit to the old marker.
        if (!room_released_sample.placement_groups.empty()) {
            auto speculative_stage = stage;
            for (auto& node : speculative_stage.nodes)
                if (room_released_sample.placement_groups.contains(node.occurrence))
                    node.room_authoring_placement.reset();
            hits = pick_room_semantics(speculative_stage, pick, selection, overlay_hit);
        }
        if (const auto primary = default_room_semantic_pick(hits, false)) {
            const auto index = std::ranges::find(hits, *primary);
            if (index != hits.end())
                result["defaultIndex"] = index - hits.begin();
        }
        for (const auto& hit : hits) {
            const auto kind = std::visit(
                [&](const auto& id) -> const char* {
                    using T = std::decay_t<decltype(id)>;
                    if constexpr (std::is_same_v<T, core::RoomPlacementId>)
                        return hit.layout_placeholder ? "placement-layout" : "placement";
                    else if constexpr (std::is_same_v<T, core::RoomAnchorId>)
                        return "anchor";
                    else if constexpr (std::is_same_v<T, core::RoomInteractableEntryId>)
                        return "interactable";
                    else if constexpr (std::is_same_v<T, core::RoomPropId>)
                        return "prop";
                    else if constexpr (std::is_same_v<T, core::RoomCastEntryId>)
                        return "cast";
                    else if constexpr (std::is_same_v<T, core::RoomEnvironmentId>)
                        return "environment";
                    else if constexpr (std::is_same_v<T, core::RoomOverlayId>)
                        return "overlay";
                    else
                        return "hotspot";
                },
                hit.target);
            nlohmann::json entry = {
                {"kind", kind},
                {"id", std::visit([](const auto& id) { return id.text(); }, hit.target)}};
            if (hit.placement)
                entry["placementId"] = hit.placement->text();
            result["candidates"].push_back(std::move(entry));
        }
        const auto a = project_room_normalized_point(output->geometry, *start);
        const auto b = project_room_normalized_point(output->geometry, *end, true);
        if (a && b) {
            result["point"] = {a->x, a->y};
            result["delta"] = {b->x - a->x, b->y - a->y};
        }
    }
    result_json = result.dump();
    return result_json.c_str();
}

// The Room gesture endpoint never grants Stage editing authority. A released
// sample stays disposable until the editor acknowledges or replaces its Room
// publication. Every request must refer to the exact owning revision and lease.
EMSCRIPTEN_KEEPALIVE const char*
noveltea_room_viewport_gesture(const char* project, const char* record, const char* revision,
                               const char* lease, const char* request)
{
    if (!g_engine || !project || !record || !revision || !lease || !*lease || !request)
        return "";
    const auto json = nlohmann::json::parse(request, nullptr, false);
    const auto action = core::json_access::member_as<std::string>(json, "action");
    if (!action)
        return "";
    const auto view = EngineTooling::focused_room_view(*g_engine);
    const bool current = view && view->project_instance_id == project &&
                         view->record_id == record && view->revision == revision;
    const bool owns = room_gesture && room_gesture->project == project &&
                      room_gesture->record == record && room_gesture->revision == revision &&
                      room_gesture->lease == lease;
    const bool owns_lease = room_edit_lease && room_edit_lease->project == project &&
                            room_edit_lease->record == record &&
                            room_edit_lease->revision == revision &&
                            room_edit_lease->lease == lease;
    if (*action == "deconfigure") {
        if (owns_lease)
            clear_room_edit(false);
        return owns_lease ? "true" : "";
    }
    if (*action == "suspend") {
        if (!owns_lease)
            return "";
        // Publication invalidates geometry samples but not the workspace lens.
        // Resolve the lens against the new occurrence IDs before retiring the old lease.
        room_workspace_views = EngineTooling::focused_room_workspace_views(*g_engine);
        room_gesture.reset();
        room_released.clear();
        room_released_sample = {};
        room_marquee.reset();
        room_edit_lease->suspended = true;
        EngineTooling::clear_focused_room_overlay(*g_engine);
        if (!view || view->project_instance_id != project || view->record_id != record ||
            !apply_room_workspace(view->generation)) {
            room_workspace_views.clear();
            EngineTooling::clear_focused_room_samples(*g_engine);
        }
        return "true";
    }
    if (*action == "rebase") {
        const auto next = core::json_access::member_as<std::string>(json, "revision");
        const auto retired = json.find("retired");
        if (!owns_lease || !view || !next || view->revision != *next ||
            view->project_instance_id != project || view->record_id != record ||
            retired == json.end() || !retired->is_array() || retired->empty() ||
            retired->size() > room_released.size())
            return "";
        for (std::size_t i = 0; i < retired->size(); ++i)
            if (!(*retired)[i].is_string() || (*retired)[i] != room_released[i].id)
                return "";
        room_released.erase(room_released.begin(), room_released.begin() + retired->size());
        room_workspace_views = EngineTooling::focused_room_workspace_views(*g_engine);
        room_edit_lease->generation = view->generation;
        room_edit_lease->revision = *next;
        room_edit_lease->suspended = false;
        if (!replay_room_releases(*view->frame, view->generation, *next) ||
            !apply_room_workspace(view->generation) ||
            !EngineTooling::set_focused_room_overlay(*g_engine, view->generation, lease,
                                                     room_geometry_overlay)) {
            clear_room_releases();
            // Restore the caller's lease identity so it can suspend it.
            room_edit_lease->revision = revision;
            return "";
        }
        return "true";
    }
    if (*action == "cancel") {
        const auto id = core::json_access::member_as<std::string>(json, "id");
        if (owns && (!id || room_gesture->id == *id))
            cancel_room_gesture();
        return owns ? "true" : "";
    }
    if (*action == "clear") {
        if (owns_lease)
            clear_room_releases();
        return owns_lease ? "true" : "";
    }
    if (!current)
        return "";
    if (*action == "configure") {
        const auto selection = json.find("selection");
        const auto parsed =
            selection != json.end() ? room_edit_selection(*selection) : std::nullopt;
        if (!parsed)
            return "";
        if (owns_lease && !room_edit_lease->suspended &&
            room_edit_lease->generation == view->generation) {
            if (!room_gesture)
                room_edit_lease->selection = *parsed;
            return "true";
        }
        const bool same_room = room_workspace_project == project &&
                               room_workspace_record == record && room_workspace_lease == lease;
        core::StageViewOverrides retained_views;
        if (same_room)
            retained_views = EngineTooling::focused_room_workspace_views(*g_engine);
        clear_room_edit(same_room);
        if (!EngineTooling::set_focused_room_overlay(*g_engine, view->generation, lease,
                                                     room_geometry_overlay))
            return "";
        room_edit_lease.emplace(
            RoomViewportLease{view->generation, project, record, revision, lease, *parsed});
        room_workspace_project = project;
        room_workspace_record = record;
        room_workspace_lease = lease;
        room_workspace_views = std::move(retained_views);
        if (!room_workspace_views.empty())
            (void)apply_room_workspace(view->generation);
        return "true";
    }
    if (!owns_lease || room_edit_lease->suspended ||
        room_edit_lease->generation != view->generation)
        return "";
    if (*action == "discard-from") {
        const auto id = core::json_access::member_as<std::string>(json, "id");
        if (!id)
            return "";
        const auto it = std::ranges::find(room_released, *id, &ReleasedRoomGesture::id);
        if (it == room_released.end())
            return "";
        room_released.erase(it, room_released.end());
        room_gesture.reset();
        if (!replay_room_releases(*view->frame, view->generation, revision) ||
            !apply_room_workspace(view->generation)) {
            clear_room_releases();
            return "";
        }
        return "true";
    }
    if (*action == "select") {
        if (room_gesture)
            return "";
        const auto selection = json.find("selection");
        const auto parsed =
            selection != json.end() ? room_edit_selection(*selection) : std::nullopt;
        if (!parsed)
            return "";
        room_edit_lease->selection = *parsed;
        return "true";
    }
    if (*action == "marquee") {
        const auto mode = core::json_access::member_as<std::string>(json, "mode");
        if (!mode)
            return "";
        if (*mode == "end") {
            room_marquee.reset();
            return "true";
        }
        const auto mx = core::json_access::member_as<float>(json, "x");
        const auto my = core::json_access::member_as<float>(json, "y");
        if (!mx || !my || !std::isfinite(*mx) || !std::isfinite(*my))
            return "";
        const auto pt =
            EngineTooling::focused_stage_reference_point(*g_engine, {*mx, *my}, *mode != "begin");
        if (!pt)
            return "";
        if (*mode == "begin")
            room_marquee = {*pt, *pt};
        else if (*mode == "update" && room_marquee)
            room_marquee->second = *pt;
        else
            return "";
        return "true";
    }
    if (*action == "camera") {
        if (room_gesture)
            return "";
        const auto mode = core::json_access::member_as<std::string>(json, "mode");
        const auto* frame = EngineTooling::focused_room_edit_frame(*g_engine);
        if (!mode || !frame || !frame->snapshot || frame->snapshot->stages.size() != 1)
            return "";
        const auto output = std::ranges::find_if(frame->outputs, [&](const auto& candidate) {
            return !candidate.surface && !candidate.world;
        });
        if (output == frame->outputs.end())
            return "";
        if (*mode == "reset") {
            const auto committed =
                std::ranges::find_if(view->frame->outputs, [&](const auto& candidate) {
                    return candidate.geometry.camera == output->geometry.camera &&
                           !candidate.surface && !candidate.world;
                });
            const float zoom =
                committed != view->frame->outputs.end() ? committed->geometry.projection.zoom : 1.f;
            room_workspace_views.clear();
            (void)apply_room_workspace(view->generation);
            result_json = nlohmann::json{{"zoom", zoom}}.dump();
            return result_json.c_str();
        }
        const auto cx = core::json_access::member_as<float>(json, "x");
        const auto cy = core::json_access::member_as<float>(json, "y");
        const auto dx = core::json_access::member_as<float>(json, "dx").value_or(0.f);
        const auto dy = core::json_access::member_as<float>(json, "dy").value_or(0.f);
        const auto dz = core::json_access::member_as<float>(json, "dz").value_or(0.f);
        if (!cx || !cy || !std::isfinite(*cx) || !std::isfinite(*cy) || !std::isfinite(dx) ||
            !std::isfinite(dy) || !std::isfinite(dz))
            return "";
        const auto pt = EngineTooling::focused_stage_reference_point(*g_engine, {*cx, *cy}, true);
        if (!pt)
            return "";
        WorkspaceCameraAction op;
        if (*mode == "pan")
            op = WorkspaceCameraAction::Pan;
        else if (*mode == "zoom")
            op = WorkspaceCameraAction::Zoom;
        else
            return "";
        const auto camera = output->geometry.camera;
        const auto existing = room_workspace_views.find(camera);
        auto candidate = existing != room_workspace_views.end()
                             ? existing->second
                             : core::StageViewOverride{output->geometry.projection,
                                                       output->geometry.camera_world};
        if (!navigate_workspace(candidate, output->geometry.viewport, op, {dx, dy, dz},
                                std::nullopt, *pt))
            return "";
        const auto* canvas_proj = std::get_if<core::Canvas2D>(&candidate.projection);
        const float zoom = canvas_proj ? canvas_proj->zoom : 1.f;
        room_workspace_views.insert_or_assign(camera, std::move(candidate));
        if (!apply_room_workspace(view->generation))
            return "";
        result_json = nlohmann::json{{"zoom", zoom}}.dump();
        return result_json.c_str();
    }
    if (room_gesture && room_gesture->generation != view->generation)
        cancel_room_gesture();
    const auto x = core::json_access::member_as<float>(json, "x");
    const auto y = core::json_access::member_as<float>(json, "y");
    if (!x || !y || !std::isfinite(*x) || !std::isfinite(*y))
        return "";
    if (*action == "begin") {
        if (room_gesture)
            return "";
        const auto id = core::json_access::member_as<std::string>(json, "id");
        if (!id || id->empty() || id->size() > 16384 ||
            std::ranges::any_of(room_released, [&](const auto& entry) { return entry.id == *id; }))
            return "";
        const auto* frame = EngineTooling::focused_room_edit_frame(*g_engine);
        if (!frame || !view->frame->snapshot || view->frame->snapshot->stages.size() != 1)
            return "";
        const auto& stage = view->frame->snapshot->stages.front();
        const auto output = std::ranges::find_if(frame->outputs, [&](const auto& candidate) {
            return !candidate.surface && !candidate.world && candidate.geometry.stage == stage.key;
        });
        const auto selection = json.find("selection");
        if (output == frame->outputs.end() || selection == json.end() || !selection->is_array() ||
            selection->empty())
            return "";
        std::vector<core::RoomAuthoringTarget> targets;
        const auto parsed = room_edit_selection(*selection);
        if (!parsed || *parsed != room_edit_lease->selection)
            return "";
        for (const auto& pick : *parsed) {
            if (pick.layout_placeholder || std::ranges::find(targets, pick.target) != targets.end())
                return "";
            targets.push_back(pick.target);
        }
        std::optional<BoundsCorner> corner;
        if (json.contains("corner")) {
            const auto value = core::json_access::member_as<std::string>(json, "corner");
            if (value == "nw")
                corner = BoundsCorner::NorthWest;
            else if (value == "ne")
                corner = BoundsCorner::NorthEast;
            else if (value == "sw")
                corner = BoundsCorner::SouthWest;
            else if (value == "se")
                corner = BoundsCorner::SouthEast;
            else
                return "";
        }
        const auto reference = EngineTooling::focused_stage_reference_point(*g_engine, {*x, *y});
        if (!reference)
            return "";
        const auto& geometry = output->geometry;
        const auto point = project_room_normalized_point(geometry, *reference);
        auto plan = RoomGeometryGesture::begin(stage, geometry, targets, corner,
                                               &room_released_sample, *id);
        if (!point || !plan)
            return "";
        // Freeze just the evaluated camera lens, not the whole sprite list.
        core::CanvasStageOutputFrame basis{
            geometry.stage, geometry.camera, geometry.viewport, false, {}, {}};
        basis.projection = geometry.projection;
        basis.camera_world = geometry.camera_world;
        room_gesture.emplace(RoomViewportGesture{view->generation, project, record, revision, lease,
                                                 *id, std::move(targets), corner, std::move(*plan),
                                                 std::move(basis), *point});
        return "true";
    }
    if (!owns || !room_gesture || (*action != "update" && *action != "release"))
        return "";
    const auto reference = EngineTooling::focused_stage_reference_point(*g_engine, {*x, *y}, true);
    const auto point = reference
                           ? project_room_normalized_point(room_gesture->basis, *reference, true)
                           : std::nullopt;
    auto sample = point ? room_gesture->plan.sample(
                              {point->x - room_gesture->start.x, point->y - room_gesture->start.y})
                        : std::nullopt;
    if (!sample) {
        cancel_room_gesture();
        return "";
    }
    room_gesture->last_delta = {point->x - room_gesture->start.x, point->y - room_gesture->start.y};
    room_gesture->last_sample = *sample;
    if (!apply_room_workspace(view->generation)) {
        cancel_room_gesture();
        return "";
    }
    if (*action == "update")
        return "true";
    if (!sample->changed) {
        cancel_room_gesture();
        return "{\"noop\":true}";
    }
    room_released.push_back({room_gesture->id, std::move(room_gesture->targets),
                             room_gesture->corner, room_gesture->last_delta});
    room_released_sample.merge(room_gesture->last_sample);
    room_gesture.reset();
    nlohmann::json result;
    if (sample->resized) {
        const auto& b = *sample->resized;
        // Keep normalized bounds valid after float-to-double conversion.
        result = {{"kind", "resize"},
                  {"bounds",
                   {{"x", b.x},
                    {"y", b.y},
                    {"width", std::min<double>(b.width, 1.0 - b.x)},
                    {"height", std::min<double>(b.height, 1.0 - b.y)}}}};
    } else {
        result = {{"kind", "translate"},
                  {"delta", {{"x", sample->delta.x}, {"y", sample->delta.y}}}};
    }
    result_json = result.dump();
    return result_json.c_str();
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_pick(float x, float y)
{
    if (!g_engine || !configured_generation || overlay.dragging())
        return "";
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
    if (!view || view->generation != *configured_generation || !point || !frame)
        return "";
    nlohmann::json path = nlohmann::json::array();
    std::vector<ViewportPickOutput> outputs;
    outputs.reserve(frame->outputs.size());
    for (const auto& output : frame->outputs)
        outputs.push_back(make_pick_output(*frame, output, true));
    if (const auto* node =
            pick_viewport_node(*frame->snapshot, outputs,
                               {0, 0, frame->viewport.width, frame->viewport.height}, *point)) {
        path = address_json(node->key.address);
    }
    result_json = path.dump();
    return result_json.c_str();
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_hover(float x, float y, unsigned modifiers)
{
    hovered_node.reset();
    gizmo_hover.reset();
    // Ctrl, Alt and Meta are carried for the subsequent native manipulator slices.
    const bool shift = (modifiers & 1u) != 0;
    const bool space = (modifiers & 16u) != 0;
    hover_point.reset();
    if (!g_engine || !configured_generation || overlay.dragging() || marquee || !std::isfinite(x) ||
        !std::isfinite(y) || x < 0 || x > 1 || y < 0 || y > 1)
        return "default";
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
    if (!view || view->generation != *configured_generation || !point || !frame || !frame->snapshot)
        return "default";
    hover_point = *point;
    const auto ui = EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
    const char* empty_cursor = "default";
    bool found_viewport = false;
    for (auto output = frame->outputs.rbegin(); output != frame->outputs.rend(); ++output) {
        if (output->surface || !output->geometry.viewport.contains(*point))
            continue;
        if (!found_viewport) {
            empty_cursor = "crosshair";
            found_viewport = true;
        }
        if (space && !output->world)
            return "grab";
        const auto stage = std::ranges::find_if(frame->snapshot->stages, [&](const auto& item) {
            return item.key == output->geometry.stage;
        });
        if (stage == frame->snapshot->stages.end())
            return "default";
        if (output->world) {
            if (const auto* node = selected_node(*stage);
                node && selected_addresses.size() == 1 && overlay.writable(*stage, *node) &&
                (selected_operation.tool == EditTool::Select ||
                 selected_operation.tool == EditTool::Move)) {
                if (overlay.hit_attachment_handle(output->world->geometry, *node, view->generation,
                                                  *point, 8 * ui))
                    return "grab";
                if (const auto bounds = editable_canvas_bounds(*node))
                    if (const auto outline = project_world_text_bounds(
                            output->world->geometry, node->occurrence,
                            overlay.displayed_bounds(node->occurrence, view->generation)
                                .value_or(*bounds)))
                        if (const auto hit = hit_canvas_resize(*outline, *point, 8 * ui))
                            return hit->cursor;
            }
            if (const auto hit =
                    world_handle_hit(*stage, *output, *point, frame->ambient_samples.eval)) {
                gizmo_hover = GizmoHover{stage->key, output->geometry.camera, *hit};
                return hit->tool == EditTool::Move ? "move" : "grab";
            }
        }
        if (const auto center = group_center(*stage, *output);
            center &&
            (near_point(*center, *point, canvas_pick_radius(12, ui)) ||
             std::ranges::any_of(group_axis_handles(*output, *center), [&](const auto& handle) {
                 return near_point(handle.tip, *point, canvas_pick_radius(10, ui));
             })))
            return "move";
        if (const auto* node = selected_node(*stage);
            node && !output->world &&
            (overlay.writable(*stage, *node) ||
             overlay.can_transform(*stage, *node, selected_operation,
                                   &frame->ambient_samples.eval)) &&
            selected_addresses.size() == 1) {
            const auto center = node_handle(*stage, *output, *node);
            if (!output->world && pivot_edit) {
                if (center &&
                    overlay.can_transform(*stage, *node, compensated_pivot_operation(),
                                          &frame->ambient_samples.eval) &&
                    near_point(*center, *point, canvas_pick_radius(12, ui)))
                    return "crosshair";
                return "default";
            }
            if (overlay.writable(*stage, *node) &&
                (selected_operation.tool == EditTool::Move ||
                 selected_operation.tool == EditTool::Select) &&
                canvas_resize_basis(output->geometry, *node)) {
                const auto bounds = overlay.displayed_bounds(node->occurrence, view->generation)
                                        .value_or(*editable_canvas_bounds(*node));
                if (const auto outline = project_canvas_bounds(output->geometry, *node, bounds)) {
                    if (const auto hit =
                            hit_canvas_resize(*outline, *point, canvas_resize_pick_radius(ui)))
                        return hit->cursor;
                    if (overlay.can_transform(*stage, *node, {EditTool::Rotate, EditAxis::Z},
                                              &frame->ambient_samples.eval) &&
                        hit_canvas_rotation(*outline, *point, canvas_pick_radius(8, ui),
                                            canvas_size(18, ui)))
                        return "grab";
                }
            }
            if (center &&
                overlay.can_transform(*stage, *node, selected_operation,
                                      &frame->ambient_samples.eval) &&
                selected_operation.tool == EditTool::Rotate &&
                std::abs(std::hypot(center->x - point->x, center->y - point->y) -
                         canvas_size(42, ui)) < canvas_pick_radius(8, ui))
                return "grab";
            if (center &&
                overlay.can_transform(*stage, *node, selected_operation,
                                      &frame->ambient_samples.eval) &&
                (hit_axis(*output, *node, *center, *point, selected_operation) ||
                 near_point(*center, *point, output->world ? 16 : canvas_pick_radius(12, ui))))
                return (selected_operation.tool == EditTool::Move ||
                        selected_operation.tool == EditTool::Select)
                           ? "move"
                           : "grab";
        }
        const auto pick_output = make_pick_output(*frame, *output, true);
        const auto* hit =
            pick_viewport_output(*frame->snapshot, pick_output,
                                 {0, 0, frame->viewport.width, frame->viewport.height}, *point);
        if (hit) {
            if (output->world)
                hovered_node = hit->key;
            return (selected_addresses.size() <= 1 ||
                    (selected(*hit) &&
                     (output->world
                          ? (world_group_operation().tool == EditTool::Move ||
                             world_group_operation().tool == EditTool::Select) &&
                                !selected_world_gizmo(*stage, *output, frame->ambient_samples.eval)
                                     .empty()
                          : group_center(*stage, *output).has_value()))) &&
                           overlay.can_transform(*stage, *hit, effective_operation(),
                                                 &frame->ambient_samples.eval) &&
                           (!shift || (!output->world && selected(*hit)))
                       ? "move"
                       : "default";
        }
    }
    return empty_cursor;
}

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_set_selection(const char* selection)
{
    if (!g_engine || !configured_generation || overlay.dragging())
        return 0;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    if (!view || view->generation != *configured_generation)
        return 0;
    workspace_zoom.reset();
    return parse_selection(selection) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_marquee(const char* action, float x,
                                                                float y)
{
    if (!g_engine || !configured_generation || overlay.dragging() || !action)
        return "";
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const std::string_view mode{action};
    const auto point =
        EngineTooling::focused_stage_reference_point(*g_engine, {x, y}, mode != "begin");
    const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
    if (!view || view->generation != *configured_generation || !point || !frame)
        return "";
    if (mode == "begin") {
        workspace_zoom.reset();
        for (auto it = frame->outputs.rbegin(); it != frame->outputs.rend(); ++it) {
            if (it->surface || !it->geometry.viewport.contains(*point))
                continue;
            marquee = Marquee{it->geometry.stage, it->geometry.camera, *point, *point};
            return "[]";
        }
        return "";
    }
    if (!marquee || (mode != "update" && mode != "release"))
        return "";
    marquee->end = *point;
    if (mode == "update")
        return "[]";
    const auto selection = std::exchange(marquee, std::nullopt);
    nlohmann::json paths = nlohmann::json::array();
    for (const auto& output : frame->outputs) {
        if (output.surface || output.geometry.stage != selection->stage ||
            output.geometry.camera != selection->camera)
            continue;
        const auto stage = std::ranges::find_if(frame->snapshot->stages, [&](const auto& item) {
            return item.key == output.geometry.stage;
        });
        if (stage == frame->snapshot->stages.end())
            return "";
        const auto occurrences =
            output.world
                ? marquee_world_nodes(*stage, output.world->geometry, selection->start,
                                      selection->end)
                : marquee_canvas_nodes(*stage, output.geometry, selection->start, selection->end);
        for (const auto& node : stage->nodes)
            if (std::ranges::find(occurrences, node.occurrence) != occurrences.end()) {
                auto path = address_json(node.key.address);
                if (!path.empty())
                    paths.push_back(std::move(path));
            }
        break;
    }
    result_json = paths.dump();
    return result_json.c_str();
}

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_camera(const char* action, float x, float y, float dx,
                                                  float dy, float dz)
{
    hovered_node.reset();
    gizmo_hover.reset();
    hover_point.reset();
    if (!g_engine || !configured_generation || overlay.dragging() || !action)
        return 0;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    if (!view || view->generation != *configured_generation)
        return 0;
    const std::string_view camera_action(action);
    if (camera_action != "zoom")
        workspace_zoom.reset();
    if (camera_action == "stop-zoom")
        return 1;
    if (camera_action == "reset") {
        workspace_views.clear();
        // Fit is a disposable reference-canvas view, independent of the
        // authored Canvas camera's pan, rotation and zoom.
        if (view->frame)
            for (const auto& output : view->frame->outputs)
                if (!output.surface && !output.world)
                    workspace_views.insert_or_assign(
                        output.geometry.camera, fit_canvas_workspace(output.geometry.projection));
        return apply_workspace(view->generation) ? 1 : 0;
    }
    if (std::string_view(action) == "frame") {
        const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
        if (!frame || !frame->snapshot)
            return 0;
        for (const auto& output : frame->outputs) {
            if (output.surface)
                continue;
            const auto stage = std::ranges::find_if(frame->snapshot->stages, [&](const auto& s) {
                return s.key == output.geometry.stage;
            });
            if (stage == frame->snapshot->stages.end())
                continue;
            auto fitted =
                output.world
                    ? frame_world_selection(*stage, output.world->geometry, selected_addresses,
                                            frame->ambient_samples.eval.visibility)
                    : frame_canvas_selection(*stage, output.geometry, selected_addresses,
                                             frame->ambient_samples.eval.visibility);
            if (fitted)
                workspace_views.insert_or_assign(output.geometry.camera, std::move(*fitted));
            else if (selected_addresses.empty())
                workspace_views.erase(output.geometry.camera);
        }
        return apply_workspace(view->generation) ? 1 : 0;
    }
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    if (!point)
        return 0;
    const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
    if (!frame)
        return 0;
    for (auto it = frame->outputs.rbegin(); it != frame->outputs.rend(); ++it) {
        if (it->surface || !it->geometry.viewport.contains(*point))
            continue;
        const auto mode = std::string_view(action);
        WorkspaceCameraAction operation;
        if (mode == "pan")
            operation = WorkspaceCameraAction::Pan;
        else if (mode == "zoom")
            operation = WorkspaceCameraAction::Zoom;
        else if (mode == "orbit")
            operation = WorkspaceCameraAction::Orbit;
        else if (mode == "look")
            operation = WorkspaceCameraAction::Look;
        else if (mode == "fly")
            operation = WorkspaceCameraAction::Fly;
        else
            return 0;
        const auto camera = it->geometry.camera;
        const auto existing = workspace_views.find(camera);
        auto candidate = existing != workspace_views.end() ? existing->second
                         : it->world ? core::StageViewOverride{it->world->geometry.projection,
                                                               it->world->geometry.camera_world}
                                     : core::StageViewOverride{it->geometry.projection,
                                                               it->geometry.camera_world};
        std::optional<Vec3> orbit_target;
        if (it->world && selected_address) {
            const auto stage = std::ranges::find_if(frame->snapshot->stages, [&](const auto& s) {
                return s.key == it->geometry.stage;
            });
            if (stage != frame->snapshot->stages.end())
                if (const auto* node = selected_node(*stage)) {
                    const auto& poses = it->world->geometry.evaluated_nodes;
                    const auto pose = std::ranges::find_if(
                        poses, [&](const auto& p) { return p.occurrence == node->occurrence; });
                    if (pose != poses.end())
                        orbit_target = core::transform_point(pose->transform.world,
                                                             pose->transform.local.pivot);
                }
        }
        if (operation == WorkspaceCameraAction::Zoom) {
            if (!std::isfinite(dz) || dz == 0 || marquee)
                return 0;
            const auto viewport = it->geometry.viewport;
            // Retarget the active burst rather than restarting its velocity.
            if (!workspace_zoom || workspace_zoom->camera != camera ||
                workspace_zoom->generation != view->generation ||
                workspace_zoom->viewport.x != viewport.x ||
                workspace_zoom->viewport.y != viewport.y ||
                workspace_zoom->viewport.width != viewport.width ||
                workspace_zoom->viewport.height != viewport.height) {
                const auto motion = WorkspaceZoomMotion::create();
                if (!motion)
                    return 0;
                // With no selection, retain the existing default target
                // (10 units forward) for the duration of the wheel burst.
                if (it->world && !orbit_target) {
                    const auto eye = core::transform_point(candidate.world, {});
                    const auto forward = core::transform_vector(candidate.world, {0, 0, -10});
                    orbit_target = Vec3{eye.x + forward.x, eye.y + forward.y, eye.z + forward.z};
                }
                workspace_zoom = PendingWorkspaceZoom{camera,
                                                      view->generation,
                                                      viewport,
                                                      *point,
                                                      orbit_target,
                                                      *motion,
                                                      std::chrono::steady_clock::now()};
                workspace_views.insert_or_assign(camera, std::move(candidate));
            }
            workspace_zoom->anchor = *point;
            return workspace_zoom->motion.add(std::clamp(static_cast<double>(dz), -.6, .6)) ? 1 : 0;
        }
        if (!navigate_workspace(candidate, it->geometry.viewport, operation, {dx, dy, dz},
                                orbit_target, *point))
            return 0;
        workspace_views.insert_or_assign(camera, std::move(candidate));
        return apply_workspace(view->generation) ? 1 : 0;
    }
    return 0;
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_project_canvas_point(float x, float y)
{
    if (!g_engine || !configured_generation)
        return "";
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
    if (!view || view->generation != *configured_generation || !point || !frame)
        return "";
    for (auto it = frame->outputs.rbegin(); it != frame->outputs.rend(); ++it) {
        if (it->surface || !it->geometry.viewport.contains(*point))
            continue;
        if (it->world)
            return "";
        const auto projected = project_canvas_point(it->geometry, *point);
        if (!projected)
            return "";
        result_json = nlohmann::json::array({projected->x, projected->y}).dump();
        return result_json.c_str();
    }
    return "";
}

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_begin(const char* project, const char* record,
                                                      const char* revision, const char* path_json,
                                                      float x, float y, const char* tool,
                                                      const char* axis, int handles_only)
{
    if (!g_engine || overlay.dragging() || selected_addresses.size() > 1 || !project || !record ||
        !revision || !path_json)
        return 0;
    workspace_zoom.reset();
    hover_point.reset();
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    if (!view || !point || configured_generation != view->generation ||
        view->project_instance_id != project || view->record_id != record ||
        view->revision != revision)
        return 0;
    const auto address = parse_address(path_json);
    if (!address || composition_owner != view->composition_owner)
        return 0;
    const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
    if (!frame)
        return 0;
    const auto& snapshot = *frame->snapshot;
    const auto parsed = parse_operation(tool, axis);
    if (!parsed)
        return 0;
    const bool already_selected = selected_address && *selected_address == *address;
    auto operation = *parsed;
    operation.orientation = selected_operation.orientation;
    hovered_node.reset();
    gizmo_hover.reset();
    // Choose the topmost visible viewport at the pointer, not an occluded one.
    // Transparent empty space or alpha holes in a later output pass through to
    // earlier outputs; opaque coverage in a later output occludes them.
    for (auto output = frame->outputs.rbegin(); output != frame->outputs.rend(); ++output) {
        if (output->surface || !output->geometry.viewport.contains(*point))
            continue;
        const auto pick_output = make_pick_output(*frame, *output, true);
        const auto* hit_node = pick_viewport_output(
            snapshot, pick_output, {0, 0, frame->viewport.width, frame->viewport.height}, *point);
        const auto stage = std::ranges::find_if(snapshot.stages, [&](const auto& item) {
            return item.key == output->geometry.stage &&
                   item.stage.text() == (composition_owner ? "preview-composition" : record);
        });
        if (stage == snapshot.stages.end()) {
            if (hit_node)
                return 0;
            continue;
        }
        const auto node = std::ranges::find_if(stage->nodes, [&](const auto& item) {
            return item.key.address == *address &&
                   (overlay.writable(*stage, item) ||
                    overlay.can_transform(*stage, item, operation, &frame->ambient_samples.eval));
        });
        if (node == stage->nodes.end()) {
            if (hit_node)
                return 0;
            continue;
        }
        auto candidate_operation = operation;
        if (already_selected && output->world && selected_addresses.size() == 1 &&
            overlay.writable(*stage, *node) &&
            (operation.tool == EditTool::Select || operation.tool == EditTool::Move)) {
            const auto ui = EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
            if (const auto hit = overlay.hit_attachment_handle(output->world->geometry, *node,
                                                               view->generation, *point, 8 * ui);
                hit &&
                overlay.begin_attachment_resize(*stage, output->world->geometry, node->occurrence,
                                                *point, *hit, view->generation)) {
                preserve_workspace_views(*frame);
                generation = view->generation;
                return 4;
            }
            if (const auto bounds = editable_canvas_bounds(*node))
                if (const auto outline = project_world_text_bounds(
                        output->world->geometry, node->occurrence,
                        overlay.displayed_bounds(node->occurrence, view->generation)
                            .value_or(*bounds))) {
                    const auto ui =
                        EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
                    if (const auto hit = hit_canvas_resize(*outline, *point, 8 * ui);
                        hit && overlay.begin_world_text_resize(*stage, output->world->geometry,
                                                               node->occurrence, *point,
                                                               hit->corner, view->generation)) {
                        preserve_workspace_views(*frame);
                        generation = view->generation;
                        return 2;
                    }
                }
        }
        const auto handle =
            already_selected && !output->world ? node_handle(*stage, *output, *node) : std::nullopt;
        const auto world_hit =
            already_selected && output->world && selected_addresses.size() == 1
                ? world_handle_hit(*stage, *output, *point, frame->ambient_samples.eval)
                : std::nullopt;
        if (world_hit)
            candidate_operation = *world_hit;
        else if (candidate_operation.tool == EditTool::Select)
            candidate_operation.tool = EditTool::Move;
        const auto ui = EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
        bool exterior_rotate = false;
        if (!output->world && pivot_edit && already_selected && selected_addresses.size() == 1 &&
            handle &&
            overlay.can_transform(*stage, *node, compensated_pivot_operation(),
                                  &frame->ambient_samples.eval) &&
            near_point(*handle, *point, canvas_pick_radius(12, ui))) {
            if (!overlay.begin_canvas_move(*stage, output->geometry, node->occurrence, *point,
                                           view->generation, compensated_pivot_operation()))
                return 0;
            preserve_workspace_views(*frame);
            generation = view->generation;
            return 1;
        }
        if (!output->world && overlay.writable(*stage, *node) && already_selected &&
            selected_addresses.size() == 1 && candidate_operation.tool == EditTool::Move &&
            !pivot_edit && canvas_resize_basis(output->geometry, *node)) {
            const auto bounds = overlay.displayed_bounds(node->occurrence, view->generation)
                                    .value_or(*editable_canvas_bounds(*node));
            if (const auto outline = project_canvas_bounds(output->geometry, *node, bounds)) {
                if (const auto hit =
                        hit_canvas_resize(*outline, *point, canvas_resize_pick_radius(ui));
                    hit && overlay.begin_canvas_resize(*stage, output->geometry, node->occurrence,
                                                       *point, hit->corner, view->generation)) {
                    preserve_workspace_views(*frame);
                    generation = view->generation;
                    return 2;
                }
                exterior_rotate =
                    overlay.can_transform(*stage, *node, {EditTool::Rotate, EditAxis::Z},
                                          &frame->ambient_samples.eval) &&
                    hit_canvas_rotation(*outline, *point, canvas_pick_radius(8, ui),
                                        canvas_size(18, ui));
                if (exterior_rotate)
                    candidate_operation = {EditTool::Rotate, EditAxis::Z};
            }
        }
        if (!output->world && effective_pivot_edit())
            return 0;
        const bool ring_hit =
            !output->world && handle && candidate_operation.tool == EditTool::Rotate &&
            std::abs(std::hypot(handle->x - point->x, handle->y - point->y) - canvas_size(42, ui)) <
                canvas_pick_radius(8, ui);
        const auto axis_hit = !output->world && handle
                                  ? hit_axis(*output, *node, *handle, *point, candidate_operation)
                                  : std::nullopt;
        if (axis_hit && overlay.can_transform(*stage, *node, {candidate_operation.tool, *axis_hit},
                                              &frame->ambient_samples.eval))
            candidate_operation.axis = *axis_hit;
        else if (axis_hit)
            return 0;
        const bool handle_hit =
            world_hit || exterior_rotate || ring_hit || axis_hit ||
            (handle &&
             near_point(*handle, *point, output->world ? 16 : canvas_pick_radius(12, ui)));
        if (!handle_hit && !hit_node)
            continue;
        if (handles_only && !handle_hit)
            return 0;
        if (!handle_hit && hit_node != &*node)
            return 0;
        if (!overlay.can_transform(*stage, *node, candidate_operation,
                                   &frame->ambient_samples.eval))
            return 0;
        if (output->world) {
            if (!world_hit && candidate_operation.tool != EditTool::Move)
                return 0; // Scene pick selects; Rotate/Scale start only on a gizmo.
            const auto& geometry = output->world->geometry;
            if (!overlay.begin_world_move(*stage, geometry, node->occurrence, *point,
                                          view->generation, candidate_operation))
                return 0;
            select_addresses({node->key.address});
            preserve_workspace_views(*frame);
            generation = view->generation;
            return overlay.local_fallback() ? 3 : 1;
        }
        // The first vertical slice grabs a selected visual by its exact
        // projected quad. No browser-side geometry reconstruction is needed.
        if (!overlay.begin_canvas_move(*stage, output->geometry, node->occurrence, *point,
                                       view->generation, candidate_operation))
            return 0;
        select_addresses({node->key.address});
        preserve_workspace_views(*frame);
        generation = view->generation;
        return 1;
    }
    return 0;
}

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_begin_group(float x, float y, const char* axis,
                                                            int handles_only)
{
    if (!g_engine || !configured_generation || overlay.dragging() || selected_addresses.size() < 2)
        return 0;
    workspace_zoom.reset();
    hover_point.reset();
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
    const auto operation = parse_operation("move", axis);
    hovered_node.reset();
    gizmo_hover.reset();
    if (!view || view->generation != *configured_generation || !point || !frame || !operation)
        return 0;
    for (auto output = frame->outputs.rbegin(); output != frame->outputs.rend(); ++output) {
        if (output->surface || !output->geometry.viewport.contains(*point))
            continue;
        const auto pick_output = make_pick_output(*frame, *output, true);
        const auto* hit =
            pick_viewport_output(*frame->snapshot, pick_output,
                                 {0, 0, frame->viewport.width, frame->viewport.height}, *point);
        const auto stage = std::ranges::find_if(frame->snapshot->stages, [&](const auto& item) {
            return item.key == output->geometry.stage &&
                   item.stage.text() ==
                       (composition_owner ? "preview-composition" : workspace_record);
        });
        if (stage == frame->snapshot->stages.end()) {
            if (hit)
                return 0;
            continue;
        }
        std::vector<core::StageOccurrenceId> occurrences;
        bool all_present = true;
        for (const auto& address : selected_addresses) {
            const auto node = std::ranges::find_if(
                stage->nodes, [&](const auto& item) { return item.key.address == address; });
            if (node == stage->nodes.end()) {
                all_present = false;
                break;
            }
            occurrences.push_back(node->occurrence);
        }
        if (!all_present) {
            if (hit)
                return 0;
            continue;
        }
        const auto center = group_center(*stage, *output);
        const auto ui = EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
        auto axis = operation->axis;
        bool handle_hit = false;
        if (center) {
            handle_hit = near_point(*center, *point, canvas_pick_radius(12, ui));
            for (const auto& handle : group_axis_handles(*output, *center)) {
                if (near_point(handle.tip, *point, canvas_pick_radius(10, ui))) {
                    axis = handle.axis;
                    handle_hit = true;
                    break;
                }
            }
        }
        const auto gizmo =
            output->world ? world_handle_hit(*stage, *output, *point, frame->ambient_samples.eval)
                          : std::nullopt;
        if (!gizmo && !handle_hit && !hit)
            continue;
        if (!gizmo && !handle_hit && (handles_only || !selected(*hit)))
            return 0;
        bool started = false;
        if (output->world) {
            auto world_operation = gizmo.value_or(world_group_operation());
            if (!gizmo && world_operation.tool == EditTool::Select)
                world_operation.tool = EditTool::Move;
            if (!gizmo && world_operation.tool != EditTool::Move)
                return 0;
            started =
                overlay.begin_world_group_transform(*stage, output->world->geometry, occurrences,
                                                    *point, view->generation, world_operation);
        } else {
            started = overlay.begin_canvas_group_move(*stage, output->geometry, occurrences, *point,
                                                      view->generation, axis);
        }
        if (!started)
            return 0;
        preserve_workspace_views(*frame);
        generation = view->generation;
        active_group = true;
        return 1;
    }
    return 0;
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_readout()
{
    const auto readout = overlay.readout();
    if (!readout)
        return "";
    result_json = nlohmann::json{{"handle", readout->handle},
                                 {"deltaSummary", readout->delta_summary},
                                 {"localFallback", readout->local_fallback}}
                      .dump();
    return result_json.c_str();
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_update(float x, float y, unsigned modifiers)
{
    if (!update(x, y, modifiers))
        return "";
    if (const auto bounds = overlay.bounds_sample(*generation))
        return bounds_json(*bounds);
    if (active_group)
        return group_json(overlay.group_samples(*generation));
    const auto samples = overlay.samples(*generation);
    return sample_json(samples.begin()->second);
}

EMSCRIPTEN_KEEPALIVE const char*
noveltea_viewport_edit_release(float x, float y, const char* overlay_id, unsigned modifiers)
{
    if (!overlay_id || !*overlay_id)
        return "";
    if (!update(x, y, modifiers))
        return "";
    if (overlay.resizing()) {
        const auto bounds = overlay.promote_bounds(overlay_id, *generation);
        if (!bounds) {
            cancel();
            return "";
        }
        generation.reset();
        return bounds_json(*bounds);
    }
    if (active_group) {
        const auto samples = overlay.promote_group(overlay_id, *generation);
        if (samples.empty()) {
            cancel();
            return "";
        }
        generation.reset();
        active_group = false;
        return group_json(samples);
    }
    const auto sample = overlay.promote(overlay_id, *generation);
    if (!sample) {
        cancel();
        return "";
    }
    generation.reset();
    return sample_json(*sample);
}

EMSCRIPTEN_KEEPALIVE int noveltea_preview_apply_stage_transform_delta(const char* encoded)
{
    if (!g_engine || !encoded)
        return 0;
    auto decoded = core::editor::decode_stage_transform_delta_request_text(encoded);
    if (!decoded)
        return 0;
    const auto& request = decoded.value();
    const auto& retired = request.delta.retired_overlay_ids;
    std::optional<core::StageTransformSamples> remaining;
    if (!retired.empty()) {
        const auto view = EngineTooling::focused_stage_view(*g_engine);
        if (!view)
            return 0;
        remaining = overlay.samples_after_retirement(view->generation, retired);
        if (!remaining)
            return 0;
    }
    if (!EngineTooling::apply_stage_transform_delta(*g_engine, request, std::move(remaining)))
        return 0;
    overlay.retire_prefix(retired.size());
    return 1;
}

EMSCRIPTEN_KEEPALIVE int noveltea_preview_set_focused_sample_time(const char* encoded)
{
    if (!g_engine || !encoded)
        return 0;
    auto decoded = core::editor::decode_focused_preview_sample_time_request_text(encoded);
    return decoded && EngineTooling::set_focused_preview_sample_time(*g_engine, decoded.value())
               ? 1
               : 0;
}

EMSCRIPTEN_KEEPALIVE void noveltea_viewport_edit_cancel() { cancel(); }
EMSCRIPTEN_KEEPALIVE void noveltea_viewport_edit_clear() { cancel(true); }
EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_discard_from(const char* id)
{
    if (!id || !overlay.discard_from(id))
        return 0;
    cancel();
    return 1;
}

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_rebase(const char* project, const char* record,
                                                       const char* revision, const char* retired,
                                                       const char* lease)
{
    if (!g_engine || !configured_generation || !project || !record || !revision || !retired ||
        !lease || workspace_lease != lease)
        return 0;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    if (!view || !view->frame || !view->frame->snapshot || workspace_project != project ||
        workspace_record != record || view->project_instance_id != project ||
        view->record_id != record || view->revision != revision ||
        composition_owner != view->composition_owner)
        return 0;
    const auto ids = nlohmann::json::parse(retired, nullptr, false);
    if (!ids.is_array() || ids.size() > 8192)
        return 0;
    std::vector<std::string> retired_ids;
    retired_ids.reserve(ids.size());
    for (const auto& id : ids) {
        auto value = core::json_access::get<std::string>(id);
        if (!value)
            return 0;
        retired_ids.push_back(std::move(*value));
    }
    if (!overlay.rebind(*view->frame->snapshot, *configured_generation, view->generation,
                        retired_ids))
        return 0;
    // An acknowledged bounds edit can publish a new focused document while
    // the next marquee is still captured. Keep the rectangle in reference
    // space as long as its native viewport output survived that publication.
    if (marquee && std::ranges::none_of(view->frame->outputs, [](const auto& output) {
            return !output.surface && output.geometry.stage == marquee->stage &&
                   output.geometry.camera == marquee->camera;
        }))
        marquee.reset();
    workspace_zoom.reset();
    configured_generation = view->generation;
    if (overlay.dragging())
        generation = view->generation;
    workspace_views = EngineTooling::focused_stage_workspace_views(*g_engine);
    return apply_workspace(view->generation) && EngineTooling::set_focused_stage_overlay(
                                                    *g_engine, view->generation, workspace_lease,
                                                    selection_overlay, world_overlay_frame)
               ? 1
               : 0;
}

} // extern "C"
