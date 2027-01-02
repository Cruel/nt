#include "viewport_edit_overlay.hpp"
#include "viewport_zoom_motion.hpp"
#include "viewport_camera_preview.hpp"

#include "noveltea/animation/tween_service.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/engine_tooling.hpp"
#include "noveltea/renderer.hpp"
#include "noveltea/stage_presentation.hpp"
#include "noveltea/stage_viewport_inspection.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>
#include <emscripten/emscripten.h>

namespace noveltea::editor_preview {
namespace {
using Json = jsoncons::json;
} // namespace
extern Engine* g_engine;

namespace {
ViewportEditOverlay overlay;
std::optional<std::uint64_t> generation;
std::string result_json;
core::StageViewOverrides workspace_views;
// Dolly reference is camera state, not transient wheel-animation state.
using WorkspaceZoomTargets = std::map<core::StageOccurrenceId, Vec3>;
using WorkspaceOrbitTargets = std::map<core::StageOccurrenceId, Vec3>;
WorkspaceZoomTargets workspace_zoom_targets;
WorkspaceOrbitTargets workspace_orbit_targets;
std::string workspace_project, workspace_record, workspace_lease;
std::optional<core::CompositionId> composition_owner;
std::optional<core::editor::StageViewportInspectionRequest> inspection_request;
std::uint64_t last_inspection_seq = 0;
// A lease is input authority, not the identity of a camera. Keep only
// camera overrides across deconfiguration; never retain gesture overlays,
// selection or input authority here. The dormant snapshot is generation
// scoped so an occurrence ID cannot be reused for a different camera.
struct RetainedWorkspace {
    std::string project, record;
    std::optional<core::CompositionId> composition;
    std::uint64_t generation;
    core::StageViewOverrides views;
    WorkspaceZoomTargets zoom_targets;
    WorkspaceOrbitTargets orbit_targets;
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

ViewportCameraPreview camera_preview;
std::chrono::steady_clock::time_point camera_preview_last_sample;

// Report durable preference edits only, never intermediate geometry.
// clang-format off
EM_JS(void, report_camera_preview_preferences, (float size, int edge, float offset), {
    globalThis.NovelTeaPreviewBridge?.cameraPreviewPreferences?.({size, edge:['top','bottom','left','right'][edge], offset});
});
// clang-format on
void publish_camera_preview_preferences()
{
    if (const auto& prefs = camera_preview.preferences())
        report_camera_preview_preferences(prefs->size, static_cast<int>(prefs->edge),
                                          prefs->offset);
}
void sync_camera_preview()
{
    if (!g_engine)
        return;
    const auto metrics = EngineTooling::focused_camera_preview_metrics(*g_engine);
    if (!metrics || !camera_preview.enabled()) {
        if (EngineTooling::focused_camera_preview(*g_engine))
            (void)EngineTooling::set_focused_camera_preview(*g_engine, std::nullopt);
        return;
    }
    const auto rect = camera_preview.rect(metrics->viewport, metrics->authored);
    const auto target = camera_preview.target_rect(metrics->viewport, metrics->authored);
    (void)EngineTooling::set_focused_camera_preview(*g_engine, rect,
                                                    Size{target.width, target.height});
}
void advance_camera_preview_scale()
{
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::microseconds>(now - camera_preview_last_sample);
    camera_preview_last_sample = now;
    if (!camera_preview.enabled())
        return;
    camera_preview.advance(elapsed);
    sync_camera_preview();
}

std::optional<core::StageNodeAddress> selected_address;
std::optional<std::uint32_t> selected_model_node;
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

std::optional<WorldViewportStyle> parse_world_style(const Json& json)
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
    const auto path = core::json_access::parse(json);
    if (!path || !path->is_array() || path->size() > core::max_stage_node_depth)
        return std::nullopt;
    core::StageNodeAddress address;
    if (standalone)
        address.composition_instances.push_back(
            {core::StageNodeId::create("preview-instance").value()});
    for (const auto& part : path->array_range()) {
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

Json address_json(const core::StageNodeAddress& address)
{
    Json path = Json::array();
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
    selected_model_node.reset();
    selected_addresses = std::move(addresses);
    selected_address =
        selected_addresses.empty() ? std::nullopt : std::optional{selected_addresses.back()};
}

bool parse_selection(const char* json, bool standalone = composition_owner.has_value())
{
    if (!json)
        return false;
    auto paths = core::json_access::parse(json);
    if (!paths)
        return false;
    std::optional<std::uint32_t> model_node;
    if (paths->is_object()) {
        const auto index = core::json_access::member_as<std::uint64_t>(*paths, "modelNode");
        const auto* paths_member = core::json_access::member(*paths, "paths");
        if (!paths_member || !index || *index > UINT32_MAX)
            return false;
        model_node = static_cast<std::uint32_t>(*index);
        Json nested = *paths_member;
        *paths = std::move(nested);
    }
    if (!paths->is_array() || paths->size() > 8192)
        return false;
    std::vector<core::StageNodeAddress> addresses;
    if (!paths->empty() && paths->array_range().begin()->is_string()) {
        const auto address = parse_address(core::json_access::dump(*paths).c_str(), standalone);
        if (!address)
            return false;
        addresses.push_back(*address);
    } else
        for (const auto& path : paths->array_range()) {
            const auto address = parse_address(core::json_access::dump(path).c_str(), standalone);
            if (!address || std::ranges::find(addresses, *address) != addresses.end())
                return false;
            addresses.push_back(*address);
        }
    if (model_node && addresses.size() != 1)
        return false;
    select_addresses(std::move(addresses));
    selected_model_node = model_node;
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
    if (selected_model_node) {
        const auto* node = selected_node(stage);
        if (!node || selected_operation.tool == EditTool::Pivot)
            return {};
        const auto target =
            overlay.model_gesture_frame(stage, *node, geometry, samples, *selected_model_node);
        if (!target)
            return {};
        return world_gizmo(geometry, core::transform_point(target->parent, target->local.position),
                           target->parent, target->local, effective_operation(),
                           current_viewport_style().gizmo,
                           EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine));
    }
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

Color collider_color(const core::Collider& collider)
{
    const float alpha = collider.enabled ? .95f : .35f;
    switch (collider.role) {
    case core::ColliderRole::Trigger:
        return {.36f, .9f, .46f, alpha};
    case core::ColliderRole::Containment:
        return {.36f, .62f, 1.f, alpha};
    case core::ColliderRole::Solid:
        break;
    }
    return {1.f, .5f, .3f, alpha};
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

void world_node_helpers(QuadBatch& batch, const core::MountedStage& stage,
                        const core::WorldStageOutputFrame& geometry,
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
        if (const auto* authored = std::get_if<core::Light>(&attachment)) {
            const auto light = core::apply_light_override(*authored, node.desired_light);
            if (const auto light_world = world_light_transform(stage, geometry, node)) {
                const auto marker = world_light_marker(
                    geometry, *light_world, authored->kind,
                    EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine));
                if (marker)
                    for (const auto& edge : marker->edges)
                        world_helper_segment(batch, geometry, edge.a, edge.b, color);
                if (light)
                    for (const auto& edge : world_light_wireframe(
                             *light_world, *light, marker ? marker->world_radius : .2f))
                        world_helper_segment(batch, geometry, edge.a, edge.b, color, edge.dashed);
            }
            has_helper = true;
            continue;
        }
        if (const auto* emitter = std::get_if<core::ParticleEmitter>(&attachment)) {
            constexpr Color particle_color{.24f, .84f, .96f, .95f};
            const auto params = particle_emitter_gizmo_params(*emitter);
            for (const auto& edge : particle_emitter_wireframe(world, params, 1.f))
                world_helper_segment(batch, geometry, edge.a, edge.b, particle_color, edge.dashed);
            has_helper = true;
            continue;
        }
        if (const auto* collider = std::get_if<core::Collider>(&attachment)) {
            for (const auto& edge :
                 collider_wireframe(*collider, core::ColliderSpace::World, world))
                world_helper_segment(batch, geometry, edge.a, edge.b, collider_color(*collider),
                                     edge.dashed);
            has_helper = true;
            continue;
        }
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
        const auto reference_per_logical =
            EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
        for (const auto& node : stage->nodes) {
            if (selected(node) && !selected_model_node)
                continue;
            if (!core::stage_node_visible(*stage, node))
                continue;
            for (const auto& attachment : node.attachments)
                if (const auto* light = std::get_if<core::Light>(&attachment)) {
                    const auto world = world_light_transform(*stage, output.world->geometry, node);
                    if (!world)
                        continue;
                    if (auto marker = world_light_marker(output.world->geometry, *world,
                                                         light->kind, reference_per_logical)) {
                        const bool read_only = !overlay.writable(*stage, node);
                        for (auto& edge : marker->edges)
                            edge.read_only = read_only;
                        overlay_output.light_markers.insert(overlay_output.light_markers.end(),
                                                            marker->edges.begin(),
                                                            marker->edges.end());
                    }
                }
        }
        if (show_grid)
            overlay_output.grid_camera = output.world->geometry.matrices;
        std::vector<core::StageOccurrenceId> selection;
        for (const auto& entry : stage->nodes)
            if (selected(entry) && !selected_model_node)
                selection.push_back(entry.occurrence);
        if (selected_model_node) {
            if (const auto* node = selected_node(*stage)) {
                const auto& geometry = output.world->geometry;
                const bool read_only = !overlay.model_gesture_frame(
                    *stage, *node, geometry, frame.ambient_samples.eval, *selected_model_node);
                const auto color = read_only ? style.read_only : style.editable;
                if (style.mode != EditorSelectionStyle::Bounds)
                    overlay_output.targets.push_back(
                        {node->occurrence, true, false, read_only, selected_model_node});
                std::optional<core::PreparedModelBounds> bounds;
                for (const auto& draw : geometry.draws) {
                    const auto* part = std::get_if<core::WorldModelPrimitive>(&draw.attachment);
                    if (draw.node != node->occurrence || !part ||
                        part->node != *selected_model_node)
                        continue;
                    const auto world = core::transform_model_bounds(part->bounds, draw.world);
                    if (!world)
                        continue;
                    if (!bounds)
                        bounds = world;
                    else
                        for (std::size_t axis = 0; axis < 3; ++axis) {
                            bounds->min[axis] = std::min(bounds->min[axis], world->min[axis]);
                            bounds->max[axis] = std::max(bounds->max[axis], world->max[axis]);
                        }
                }
                if (bounds && style.mode != EditorSelectionStyle::Silhouette) {
                    const Vec3 lo{bounds->min[0], bounds->min[1], bounds->min[2]};
                    const Vec3 hi{bounds->max[0], bounds->max[1], bounds->max[2]};
                    std::array<Vec3, 8> corners;
                    for (int i = 0; i < 8; ++i)
                        corners[i] = {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y,
                                      i & 4 ? hi.z : lo.z};
                    for (int i = 0; i < 8; ++i)
                        for (int bit : {1, 2, 4}) {
                            const int j = i ^ bit;
                            if (j > i && corners[i] != corners[j])
                                overlay_output.bounds.push_back(
                                    {corners[i], corners[j], read_only});
                        }
                    world_helper_box(overlay_output.fallback, geometry, core::identity_matrix, lo,
                                     hi, color, true);
                }
            }
        }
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
            if (is_selected) {
                const bool read_only = !overlay.writable(*stage, entry);
                const auto color = read_only ? style.read_only : style.editable;
                for (const auto& edge :
                     world_socket_frame_edges(*stage, output.world->geometry, entry)) {
                    overlay_output.bounds.push_back({edge[0], edge[1], read_only});
                    world_helper_segment(overlay_output.fallback, output.world->geometry, edge[0],
                                         edge[1], color, false);
                }
                for (const auto& edge : world_humanoid_target_edges(
                         *stage, output.world->geometry, entry, frame.ambient_samples.eval,
                         frame.snapshot->desired)) {
                    overlay_output.bounds.push_back({edge[0], edge[1], read_only});
                    world_helper_segment(overlay_output.fallback, output.world->geometry, edge[0],
                                         edge[1], color, false);
                }
            }
            if (selected_model_node && is_selected)
                continue;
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
            !overlay_output.light_markers.empty() || overlay_output.grid_camera)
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
            },
            include_markers ? &frame.ambient_samples.eval.model_pose_inputs : nullptr,
            [] {
                emscripten_log(EM_LOG_WARN,
                               "model.editor_pick_triangle_cap: Model picking used bounds.");
            },
            EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine),
            [](const auto& node) { return selected(node) && !selected_model_node; },
            include_markers ? &overlay.model_deformations() : nullptr,
            [&output](std::size_t i) -> std::optional<bool> {
                if (!output.world)
                    return std::nullopt;
                const auto& commands =
                    std::get<WorldMeshBatch>(output.world->pass.content).commands;
                if (i >= commands.size() || !commands[i].model)
                    return std::nullopt;
                return commands[i].model->double_sided;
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
    auto world_outputs = world_overlay(frame);
    if (inspection_request && g_engine) {
        if (const auto view = EngineTooling::focused_stage_view(*g_engine);
            view && view->project_instance_id == inspection_request->project_instance_id &&
            view->record_id == inspection_request->record_id &&
            view->revision == inspection_request->revision) {
            editor_inspection::append_inspection_world_overlays(
                world_outputs, frame, *inspection_request, composition_owner.has_value());
        }
    }
    return {std::move(world_outputs), gizmo_overlay(frame), std::move(overlapped_2d)};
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
    if (!output.world && output.geometry.projection.workspace_uniform_scale) {
        const auto& canvas = output.geometry;
        const auto& size = canvas.projection.reference_size;
        if (const auto view = core::canvas_view_matrix(canvas.projection, canvas.camera_world,
                                                       canvas.viewport, 0, true)) {
            const std::array<Vec3, 4> corners{
                {{0, 0, 0}, {size.width, 0, 0}, {size.width, size.height, 0}, {0, size.height, 0}}};
            for (std::size_t i = 0; i < corners.size(); ++i) {
                const auto a = core::transform_point(*view, corners[i]);
                const auto b = core::transform_point(*view, corners[(i + 1) % corners.size()]);
                line(batch, {a.x, a.y}, {b.x, b.y}, {.62f, .68f, .76f, .55f}, canvas.viewport,
                     ui * .5f);
            }
        }
    }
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
            if (selected_model_node && is_selected)
                continue;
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
                    const auto effects =
                        overlay.effect_handles(*stage, geometry, entry, *configured_generation,
                                               logical, &frame.ambient_samples.eval);
                    for (const auto& handle : effects) {
                        const Color base =
                            handle.slot == 0   ? Color{.95f, .32f, .32f, 1.f}
                            : handle.slot == 1 ? Color{.28f, .86f, .44f, 1.f}
                            : handle.slot == 2 ? Color{.32f, .62f, .98f, 1.f}
                            : handle.slot == 3 ? Color{.92f, .88f, .32f, 1.f}
                            : (handle.kind == ViewportEditOverlay::EffectHandleKind::MaskOffset ||
                               handle.kind == ViewportEditOverlay::EffectHandleKind::MaskRotation ||
                               handle.kind == ViewportEditOverlay::EffectHandleKind::MaskScale)
                                ? Color{.98f, .72f, .24f, 1.f}
                                : Color{.22f, .86f, .82f, 1.f};
                        const Color guide{base.r, base.g, base.b, .65f};
                        for (const auto& seg : handle.guide_segments)
                            line(batch, seg[0], seg[1], guide, viewport, 1.5f);
                        handle_square(batch, handle.point, 7 * logical,
                                      hovered_color(base, handle.point, 8 * logical), viewport);
                    }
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
                world_node_helpers(batch, *stage, geometry, *node, color);
        } else {
            for (const auto& draw : output.geometry.sprites) {
                if (draw.node != node->occurrence)
                    continue;
                canvas_selection_outline(batch, draw.corners, color, viewport,
                                         current_viewport_style(false).selection.outline_width *
                                             ui);
            }
            if (is_selected) {
                const auto placed =
                    std::ranges::find(output.geometry.evaluated_nodes, node->occurrence,
                                      &core::EvaluatedStageNode::occurrence);
                // Follows the Node's own depth, so the outline stays on its artwork.
                const auto view = core::canvas_view_matrix(
                    output.geometry.projection, output.geometry.camera_world,
                    output.geometry.viewport, node->canvas.zpos, node->canvas.zzoom);
                if (view && placed != output.geometry.evaluated_nodes.end())
                    for (const auto& attachment : node->attachments)
                        if (const auto* collider = std::get_if<core::Collider>(&attachment))
                            for (const auto& edge :
                                 collider_wireframe(*collider, core::ColliderSpace::Canvas,
                                                    placed->transform.world)) {
                                const auto a = core::transform_point(*view, edge.a);
                                const auto b = core::transform_point(*view, edge.b);
                                line(batch, {a.x, a.y}, {b.x, b.y},
                                     canvas_gizmo_color(collider_color(*collider)), viewport,
                                     canvas_thickness(1.5f, ui));
                            }
                if (const auto* emitter = core::stage_particle_emitter(node->attachments)) {
                    const auto pose =
                        std::ranges::find(output.geometry.evaluated_nodes, node->occurrence,
                                          &core::EvaluatedStageNode::occurrence);
                    if (pose != output.geometry.evaluated_nodes.end()) {
                        constexpr Color particle_color{.24f, .84f, .96f, .95f};
                        const auto ink = canvas_gizmo_color(particle_color);
                        const float stroke = canvas_thickness(1.5f, ui);
                        const auto params = particle_emitter_gizmo_params(*emitter);
                        for (const auto& edge :
                             particle_emitter_wireframe(pose->transform.world, params, 48.f)) {
                            const auto a =
                                project_canvas_point(output.geometry, {edge.a.x, edge.a.y});
                            const auto b =
                                project_canvas_point(output.geometry, {edge.b.x, edge.b.y});
                            if (!a || !b)
                                continue;
                            if (!edge.dashed) {
                                line(batch, *a, *b, ink, viewport, stroke);
                                continue;
                            }
                            const float length = std::hypot(b->x - a->x, b->y - a->y);
                            if (!std::isfinite(length) || length < 1e-4f)
                                continue;
                            for (float d = 0.f; d < length; d += 12.f) {
                                const float t0 = d / length;
                                const float t1 = std::min(d + 6.f, length) / length;
                                line(batch, {a->x + (b->x - a->x) * t0, a->y + (b->y - a->y) * t0},
                                     {a->x + (b->x - a->x) * t1, a->y + (b->y - a->y) * t1}, ink,
                                     viewport, stroke);
                            }
                        }
                    }
                }
            }
            if (is_selected && writable && selected_addresses.size() == 1 && !pivot_edit &&
                configured_generation &&
                (selected_operation.tool == EditTool::Move ||
                 selected_operation.tool == EditTool::Select)) {
                const auto effects =
                    overlay.effect_handles(*stage, output.geometry, entry, *configured_generation,
                                           ui, &frame.ambient_samples.eval);
                for (const auto& handle : effects) {
                    const Color base =
                        handle.slot == 0   ? Color{.95f, .32f, .32f, 1.f}
                        : handle.slot == 1 ? Color{.28f, .86f, .44f, 1.f}
                        : handle.slot == 2 ? Color{.32f, .62f, .98f, 1.f}
                        : handle.slot == 3 ? Color{.92f, .88f, .32f, 1.f}
                        : (handle.kind == ViewportEditOverlay::EffectHandleKind::MaskOffset ||
                           handle.kind == ViewportEditOverlay::EffectHandleKind::MaskRotation ||
                           handle.kind == ViewportEditOverlay::EffectHandleKind::MaskScale)
                            ? Color{.98f, .72f, .24f, 1.f}
                            : Color{.22f, .86f, .82f, 1.f};
                    const Color guide{base.r, base.g, base.b, .65f};
                    for (const auto& seg : handle.guide_segments)
                        line(batch, seg[0], seg[1], canvas_gizmo_color(guide), viewport,
                             canvas_thickness(1.5f, ui));
                    handle_square(batch, handle.point, canvas_thickness(7, ui),
                                  hovered_color(base, handle.point, canvas_pick_radius(8, ui)),
                                  viewport);
                }
            }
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

void append_audio_guides(QuadBatch& batch, const RealizedStageOutput& output,
                         const core::StageAcousticFrame& acoustics)
{
    const auto stage = std::ranges::find(acoustics.snapshot->stages, output.geometry.stage,
                                         &core::MountedStage::key);
    const auto mount =
        std::ranges::find(acoustics.mounts, output.geometry.stage, &core::StageAcousticMount::key);
    if (stage == acoustics.snapshot->stages.end() || mount == acoustics.mounts.end())
        return;
    constexpr Color source_color{.38f, .82f, 1, .85f};
    constexpr Color listener_color{.83f, .95f, .50f, .85f};
    const Rect clip = output.geometry.viewport;
    const auto marker = [&](Vec2 center, Color color) {
        constexpr float radius = 6.f;
        const std::array<Vec2, 4> points{{{center.x, center.y - radius},
                                          {center.x + radius, center.y},
                                          {center.x, center.y + radius},
                                          {center.x - radius, center.y}}};
        for (std::size_t side = 0; side < points.size(); ++side)
            line(batch, points[side], points[(side + 1) % points.size()], color, clip);
    };
    bool has_source = false;
    for (const auto& node : stage->nodes) {
        const auto* source = core::stage_audio_source(node.attachments);
        const auto video = core::audible_stage_video(node.attachments);
        if (!source && !video)
            continue;
        has_source = true;
        const auto target = core::resolve_stage_acoustic_occurrence(acoustics, node.occurrence);
        if (!target)
            continue;
        const auto mode = source ? std::optional{source->mode} : video->audio->mode;
        const auto attenuation = (source ? source->attenuation : video->audio->attenuation)
                                     .value_or(core::AcousticAttenuation{});
        const auto cone =
            (source ? source->cone : video->audio->cone).value_or(core::AcousticCone{});
        if (output.world) {
            const auto& geometry = output.world->geometry;
            if (const auto point = project_world_point(geometry, target->pose.position))
                marker(*point, source_color);
            if (!selected(node) || mode != core::AcousticMode::Spatial)
                continue;
            constexpr int sides = 48;
            constexpr float turn = 2 * std::numbers::pi_v<float>;
            const auto ring = [&](float radius, const auto& point, bool dashed) {
                if (radius <= 0)
                    return;
                for (int side = 0; side < sides; ++side) {
                    const float a = turn * static_cast<float>(side) / sides;
                    const float b = turn * static_cast<float>(side + 1) / sides;
                    if (!dashed || side % 2 == 0)
                        world_helper_segment(batch, geometry, point(radius, a), point(radius, b),
                                             source_color);
                }
            };
            const auto range_point = [&](float radius, float angle) {
                const auto p = target->pose.position;
                return Vec3{p.x + radius * std::cos(angle), p.y, p.z + radius * std::sin(angle)};
            };
            ring(attenuation.min_distance, range_point, false);
            ring(attenuation.max_distance, range_point, true);
            if (attenuation.silence_distance)
                ring(*attenuation.silence_distance, range_point, true);
            const auto world = core::local_matrix(
                {.position = target->pose.position, .rotation = target->pose.rotation});
            if (!world)
                continue;
            for (const float opening : {cone.inner_degrees, cone.outer_degrees}) {
                if (opening >= 360)
                    continue;
                // Audio stores the full opening, while Spot Lights store the half-angle.
                const float half_angle = opening * std::numbers::pi_v<float> / 360.f;
                const float length = attenuation.min_distance;
                const auto cone_point = [&](float radius, float angle) {
                    return core::transform_point(*world, {radius * std::cos(angle),
                                                          radius * std::sin(angle),
                                                          -length * std::cos(half_angle)});
                };
                const float radius = length * std::sin(half_angle);
                ring(radius, cone_point, false);
                for (int side = 0; side < 4; ++side)
                    world_helper_segment(batch, geometry, target->pose.position,
                                         cone_point(radius, turn * static_cast<float>(side) / 4),
                                         source_color);
                if (cone.inner_degrees == cone.outer_degrees)
                    break;
            }
        } else {
            const auto& canvas = output.geometry;
            const auto view = core::canvas_view_matrix(canvas.projection, canvas.camera_world, clip,
                                                       node.canvas.zpos, node.canvas.zzoom);
            if (view) {
                const auto point = core::transform_point(*view, target->pose.position);
                marker({point.x, point.y}, source_color);
            }
            if (!selected(node) || !mount->listener || !mode)
                continue;
            const auto mix = core::evaluate_acoustics(
                {.pose = target->pose, .mode = *mode, .canvas = target->canvas}, mount->listener);
            if (mix) {
                const Rect lens = mount->listener->viewport;
                const float y = lens.y + lens.height - 14;
                const float x = lens.x + lens.width * (mix->pan + 1) * .5f;
                line(batch, {lens.x, y}, {lens.x + lens.width, y}, listener_color, clip);
                marker({x, y}, source_color);
            }
        }
    }
    if (!has_source || !mount->listener)
        return;
    const auto& listener = *mount->listener;
    if (output.world) {
        const auto& geometry = output.world->geometry;
        if (const auto point = project_world_point(geometry, listener.pose.position))
            marker(*point, listener_color);
        if (const auto world = core::local_matrix(
                {.position = listener.pose.position, .rotation = listener.pose.rotation}))
            world_helper_segment(batch, geometry, listener.pose.position,
                                 core::transform_point(*world, {0, 0, -1}), listener_color);
    } else {
        const Rect lens = listener.viewport;
        const std::array<Vec2, 4> corners{{{lens.x + 2, lens.y + 2},
                                           {lens.x + lens.width - 2, lens.y + 2},
                                           {lens.x + lens.width - 2, lens.y + lens.height - 2},
                                           {lens.x + 2, lens.y + lens.height - 2}}};
        for (std::size_t side = 0; side < corners.size(); ++side)
            line(batch, corners[side], corners[(side + 1) % corners.size()], listener_color, clip);
    }
}

QuadBatch selection_overlay(const RealizedStageFrame& frame)
{
    QuadBatch batch;
    if (!frame.snapshot)
        return batch;
    const auto acoustics = stage_acoustic_frame(frame, frame.outputs, {});
    for (std::size_t i = 0; i < frame.outputs.size(); ++i) {
        const auto& output = frame.outputs[i];
        if (output.surface)
            continue;
        if (!output_overlapped_by_later(frame, i)) {
            auto part = selection_overlay_for_output(frame, i);
            append_audio_guides(part, output, acoustics);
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
    if (inspection_request && g_engine) {
        if (const auto view = EngineTooling::focused_stage_view(*g_engine);
            view && view->project_instance_id == inspection_request->project_instance_id &&
            view->record_id == inspection_request->record_id &&
            view->revision == inspection_request->revision) {
            const float ui = EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
            editor_inspection::append_inspection_canvas_overlays(batch, frame, *inspection_request,
                                                                 composition_owner.has_value(),
                                                                 std::max(1.0f, ui * 1.5f));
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
        overlay.displayed_bounds_samples(current), overlay.displayed_model_samples(current),
        overlay.displayed_parameter_samples(current));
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

// Decouple World3D Stage editing from the Stage's authored camera: each World3D
// viewport starts on an independent Perspective3D workspace camera framed to the
// scene, so editing the authored camera node or authoring an orthographic-3d lens
// never hijacks or distorts the 3D editor viewport.
void seed_world_workspace_views(const RealizedStageFrame& frame)
{
    if (!frame.snapshot)
        return;
    for (const auto& output : frame.outputs) {
        if (output.surface || !output.world || workspace_views.contains(output.geometry.camera))
            continue;
        const auto stage = std::ranges::find_if(
            frame.snapshot->stages, [&](const auto& s) { return s.key == output.geometry.stage; });
        std::optional<Vec3> scene_center;
        if (stage != frame.snapshot->stages.end()) {
            scene_center = world_selection_center(*stage, output.world->geometry, {},
                                                  frame.ambient_samples.eval.visibility,
                                                  output.geometry.camera);
        }
        core::StageViewOverride candidate{output.world->geometry.projection,
                                          output.world->geometry.camera_world};
        if (!ensure_perspective_workspace(candidate, output.geometry.viewport, scene_center))
            continue;
        workspace_views.insert_or_assign(output.geometry.camera, std::move(candidate));
        if (scene_center)
            workspace_orbit_targets.insert_or_assign(output.geometry.camera, *scene_center);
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
    if (clear_released) {
        overlay.clear();
        inspection_request.reset();
        last_inspection_seq = 0;
        if (g_engine)
            EngineTooling::clear_focused_stage_inspection(*g_engine);
    } else
        overlay.cancel();
    generation.reset();
    if (g_engine) {
        const auto view = EngineTooling::focused_stage_view(*g_engine);
        if (view && view->project_instance_id == workspace_project &&
            view->record_id == workspace_record && view->composition_owner == composition_owner) {
            if (configured_generation != view->generation)
                workspace_views = EngineTooling::focused_stage_workspace_views(*g_engine);
            if (!workspace_views.empty() || !overlay.displayed_samples(view->generation).empty() ||
                !overlay.displayed_model_samples(view->generation).empty() ||
                !overlay.displayed_bounds_samples(view->generation).empty() ||
                !overlay.displayed_parameter_samples(view->generation).empty())
                (void)apply_workspace(view->generation);
            else
                EngineTooling::clear_focused_stage_samples(*g_engine);
        } else {
            workspace_views.clear();
            workspace_zoom_targets.clear();
            workspace_orbit_targets.clear();
            EngineTooling::clear_focused_stage_samples(*g_engine);
        }
    }
}

const char* effect_json(const ViewportEditOverlay::EffectSample& sample)
{
    Json parameters = Json::object();
    for (const auto& [path, value] : sample.parameters) {
        if (const auto* number = std::get_if<double>(&value))
            parameters[path] = *number;
        else if (const auto* vec2 = std::get_if<std::array<double, 2>>(&value))
            parameters[path] = Json::array({(*vec2)[0], (*vec2)[1]});
    }
    result_json = core::json_access::dump(
        Json::object({{"kind", "stage-parameter"}, {"parameters", std::move(parameters)}}));
    return result_json.c_str();
}

Json sample_value(const core::TransformOverride& sample)
{
    const auto vec = [](Vec3 value) { return Json::array({value.x, value.y, value.z}); };
    Json result = Json::object();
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
    result_json = core::json_access::dump(sample_value(sample));
    return result_json.c_str();
}

const char* group_json(const std::vector<ViewportEditOverlay::GroupSample>& samples)
{
    if (samples.empty())
        return "";
    Json transforms = Json::array();
    for (const auto& sample : samples) {
        Json path = Json::array();
        for (const auto& id : sample.source.path)
            path.push_back(id.text());
        transforms.push_back(Json::object(
            {{"nodePath", std::move(path)}, {"transform", sample_value(sample.transform)}}));
    }
    result_json = core::json_access::dump(
        Json::object({{"kind", "group"}, {"transforms", std::move(transforms)}}));
    return result_json.c_str();
}

const char* bounds_json(const ViewportEditOverlay::BoundsSample& sample)
{
    if (const auto& attachment = sample.attachment) {
        Json geometry = Json::null();
        if (const auto* box = std::get_if<core::InputBox>(&attachment->geometry)) {
            geometry = Json::object(
                {{"kind", "input-box"},
                 {"regionId", attachment->region->text()},
                 {"minimum", Json::array({box->minimum.x, box->minimum.y, box->minimum.z})},
                 {"maximum", Json::array({box->maximum.x, box->maximum.y, box->maximum.z})}});
        } else {
            const auto r = std::get<Rect>(attachment->geometry);
            geometry = Json::object(
                {{"kind", "drop-plane"},
                 {"bounds",
                  Json::object(
                      {{"x", r.x}, {"y", r.y}, {"width", r.width}, {"height", r.height}})}});
        }
        result_json = core::json_access::dump(
            Json::object({{"kind", "attachment"}, {"geometry", std::move(geometry)}}));
        return result_json.c_str();
    }
    const auto b = sample.bounds;
    result_json = core::json_access::dump(Json::object(
        {{"kind", "bounds"},
         {"bounds",
          Json::object({{"x", b.x}, {"y", b.y}, {"width", b.width}, {"height", b.height}})}}));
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

void stop_workspace_zoom()
{
    workspace_zoom.reset();
    camera_preview.settle();
    sync_camera_preview();
}

void advance_workspace_zoom()
{
    advance_camera_preview_scale();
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

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_camera_preview(int enabled, float size, int edge,
                                                          float offset)
{
    if (!g_engine || (enabled && (!std::isfinite(size) || size < ViewportCameraPreview::min_size ||
                                  size > ViewportCameraPreview::max_size || edge < 0 || edge > 3 ||
                                  !std::isfinite(offset) || offset < 0 || offset > 1)))
        return 0;
    if (!enabled) {
        camera_preview.configure(std::nullopt);
        (void)EngineTooling::set_focused_camera_preview(*g_engine, std::nullopt);
        return 1;
    }
    if (!EngineTooling::focused_camera_preview_metrics(*g_engine))
        return 0;
    camera_preview.configure(
        CameraPreviewPreferences{size, static_cast<CameraPreviewEdge>(edge), offset});
    sync_camera_preview();
    return 1;
}

// Browser glue only routes native-consumed gestures. All hit-testing, wheel
// policy, drag state, snapping and motion stay inside the native controller.
EMSCRIPTEN_KEEPALIVE int noveltea_viewport_camera_preview_input(const char* action, float x,
                                                                float y, float value)
{
    if (!g_engine || !action || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(value))
        return 0;
    const auto metrics = EngineTooling::focused_camera_preview_metrics(*g_engine);
    if (!metrics || !camera_preview.enabled())
        return 0;
    const std::string_view kind{action};
    const Vec2 point{x, y};
    const auto viewport = metrics->viewport, authored = metrics->authored;
    if (kind == "hit")
        return camera_preview.hit(point, viewport, authored);
    if (kind == "down") {
        if (!camera_preview.begin(point, viewport, authored, value == 0))
            return 0;
        sync_camera_preview();
        return 1;
    }
    if (kind == "move") {
        camera_preview.move(point, viewport, authored);
    } else if (kind == "up") {
        const auto before = camera_preview.preferences();
        if (camera_preview.finish(point, viewport, authored) &&
            before != camera_preview.preferences())
            publish_camera_preview_preferences();
    } else if (kind == "cancel") {
        camera_preview.cancel();
    } else if (kind == "wheel") {
        const auto before = camera_preview.preferences();
        if (!camera_preview.wheel(point, viewport, authored, value))
            return 0;
        if (before != camera_preview.preferences())
            publish_camera_preview_preferences();
    } else
        return 0;
    sync_camera_preview();
    return 1;
}

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_style(const char* style_json, int show_regions)
{
    if (!g_engine || show_regions < 0 || show_regions > 2)
        return 0;
    if (!style_json)
        return 0;
    const auto json = core::json_access::parse(style_json);
    if (!json || !json->is_object() || json->size() != 2)
        return 0;
    const auto* world_member = core::json_access::member(*json, "world");
    const auto* canvas_member = core::json_access::member(*json, "canvas");
    if (!world_member || !canvas_member)
        return 0;
    const auto world = parse_world_style(*world_member);
    const auto canvas = parse_world_style(*canvas_member);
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
    auto view = EngineTooling::focused_stage_view(*g_engine);
    if (!project || !*project) {
        workspace_zoom.reset();
        if (configured_generation) {
            retained_workspace.reset();
            if (view && view->project_instance_id == workspace_project &&
                view->record_id == workspace_record && view->composition_owner == composition_owner)
                retained_workspace =
                    RetainedWorkspace{workspace_project,
                                      workspace_record,
                                      composition_owner,
                                      view->generation,
                                      EngineTooling::focused_stage_workspace_views(*g_engine),
                                      workspace_zoom_targets,
                                      workspace_orbit_targets};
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
        workspace_zoom_targets.clear();
        workspace_orbit_targets.clear();
        workspace_project.clear();
        workspace_record.clear();
        workspace_lease.clear();
        camera_preview.configure(std::nullopt);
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
    const auto json = core::json_access::parse(snap_json);
    if (!json)
        return 0;
    std::optional<ViewportSnapConfig> snap;
    if (!json->is_null()) {
        if (!json->is_object() || json->size() != 4)
            return 0;
        const auto enabled = core::json_access::member_as<bool>(*json, "enabled");
        const auto move = core::json_access::member_as<float>(*json, "moveStep");
        const auto rotate = core::json_access::member_as<float>(*json, "rotateStepDeg");
        const auto scale = core::json_access::member_as<float>(*json, "scaleStep");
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
    EngineTooling::reset_focused_controller_preview(*g_engine);
    view = EngineTooling::focused_stage_view(*g_engine);
    if (!view)
        return 0;
    operation->orientation = o == "local" ? EditOrientation::Local : EditOrientation::World;
    const bool same_root = workspace_project == project && workspace_record == record &&
                           composition_owner == view->composition_owner;
    const bool same_owner = same_root && workspace_lease == lease;
    core::StageViewOverrides retained_views;
    WorkspaceZoomTargets retained_targets;
    WorkspaceOrbitTargets retained_orbit_targets;
    if (!same_owner && same_root) {
        retained_views = EngineTooling::focused_stage_workspace_views(*g_engine);
        retained_targets = workspace_zoom_targets;
        retained_orbit_targets = workspace_orbit_targets;
    } else if (!same_owner && retained_workspace && retained_workspace->project == project &&
               retained_workspace->record == record &&
               retained_workspace->composition == view->composition_owner &&
               retained_workspace->generation == view->generation) {
        retained_views = std::move(retained_workspace->views);
        retained_targets = std::move(retained_workspace->zoom_targets);
        retained_orbit_targets = std::move(retained_workspace->orbit_targets);
    }
    retained_workspace.reset();
    if (!same_owner) {
        camera_preview.configure(std::nullopt);
        (void)EngineTooling::set_focused_camera_preview(*g_engine, std::nullopt);
        overlay.clear();
        set_hit_region_visibility(0);
        workspace_views.clear();
        workspace_zoom_targets.clear();
        workspace_orbit_targets.clear();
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
    else {
        workspace_views = std::move(retained_views);
        workspace_zoom_targets = std::move(retained_targets);
        workspace_orbit_targets = std::move(retained_orbit_targets);
    }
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
    std::erase_if(workspace_zoom_targets,
                  [&](const auto& item) { return !workspace_views.contains(item.first); });
    std::erase_if(workspace_orbit_targets,
                  [&](const auto& item) { return !workspace_views.contains(item.first); });
    if (view->frame)
        seed_world_workspace_views(*view->frame);
    configured_generation = view->generation;
    if (!workspace_views.empty() || !overlay.displayed_samples(view->generation).empty() ||
        !overlay.displayed_bounds_samples(view->generation).empty() ||
        !overlay.displayed_parameter_samples(view->generation).empty())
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
    // A Room stack is mount navigation only, including empty stacks.
    const auto& frame = *view->frame;
    for (const auto& stage : frame.snapshot->stages) {
        const auto* owner = std::get_if<core::RoomPresentationOwner>(&stage.key.owner);
        if (!owner || owner->room != room.value())
            return "";
    }
    Json result = Json::null();
    if (const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y})) {
        const Rect visible_viewport{0, 0, frame.viewport.width, frame.viewport.height};
        std::vector<ViewportPickOutput> outputs;
        const auto realized_outputs = EngineTooling::focused_room_pick_outputs(*g_engine);
        outputs.reserve(realized_outputs.size());
        for (const auto& output : realized_outputs)
            outputs.push_back(make_pick_output(frame, output, false));
        if (const auto hit =
                pick_room_mount(*frame.snapshot, outputs, visible_viewport, *point, room.value())) {
            result = Json::object({{"slotId", hit->slot.text()}, {"stageId", hit->stage.text()}});
            if (hit->composition)
                result["compositionId"] = hit->composition->text();
        }
    }
    result_json = core::json_access::dump(result);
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
    Json path = Json::array();
    std::vector<ViewportPickOutput> outputs;
    outputs.reserve(frame->outputs.size());
    for (const auto& output : frame->outputs)
        outputs.push_back(make_pick_output(*frame, output, true));
    if (const auto* node =
            pick_viewport_node(*frame->snapshot, outputs,
                               {0, 0, frame->viewport.width, frame->viewport.height}, *point)) {
        path = address_json(node->key.address);
    }
    result_json = core::json_access::dump(path);
    return result_json.c_str();
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_pick_model_node(float x, float y)
{
    if (!g_engine || !configured_generation || overlay.dragging())
        return "";
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
    if (!view || view->generation != *configured_generation || !point || !frame || !frame->snapshot)
        return "";
    std::vector<ViewportPickOutput> outputs;
    for (const auto& output : frame->outputs)
        outputs.push_back(make_pick_output(*frame, output, true));
    const auto hit = pick_viewport_model_node(
        *frame->snapshot, outputs, {0, 0, frame->viewport.width, frame->viewport.height}, *point);
    if (!hit)
        return "";
    for (const auto& stage : frame->snapshot->stages)
        for (const auto& node : stage.nodes)
            if (node.occurrence == hit->occurrence) {
                const Json path = address_json(node.key.address);
                if (path.empty())
                    return "";
                result_json = core::json_access::dump(
                    Json::object({{"nodePath", path}, {"modelNode", hit->model_node}}));
                return result_json.c_str();
            }
    return "";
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
    if (const auto metrics = EngineTooling::focused_camera_preview_metrics(*g_engine);
        metrics && camera_preview.hit({x, y}, metrics->viewport, metrics->authored))
        return "grab";
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
    if (!view || view->generation != *configured_generation || !point || !frame || !frame->snapshot)
        return "default";
    hover_point = *point;
    const auto ui = EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
    const char* empty_cursor = "default";
    bool found_viewport = false;
    auto remaining_triangles = model_pick_triangle_cap;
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
                const auto effects =
                    overlay.effect_handles(*stage, output->world->geometry, *node, view->generation,
                                           ui, &frame->ambient_samples.eval);
                if (const auto hit = overlay.hit_effect_handle(effects, *point, 8 * ui))
                    return hit->cursor;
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
            if (overlay.writable(*stage, *node) && (selected_operation.tool == EditTool::Move ||
                                                    selected_operation.tool == EditTool::Select)) {
                const auto effects =
                    overlay.effect_handles(*stage, output->geometry, *node, view->generation, ui,
                                           &frame->ambient_samples.eval);
                if (const auto hit =
                        overlay.hit_effect_handle(effects, *point, canvas_pick_radius(8, ui)))
                    return hit->cursor;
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
        const auto* hit = pick_viewport_output(
            *frame->snapshot, pick_output, {0, 0, frame->viewport.width, frame->viewport.height},
            *point, &remaining_triangles);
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
    Json paths = Json::array();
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
    result_json = core::json_access::dump(paths);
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
        workspace_zoom_targets.clear();
        workspace_orbit_targets.clear();
        // Fit is a disposable reference-canvas view, independent of the
        // authored Canvas camera's pan, rotation and zoom.
        if (view->frame) {
            for (const auto& output : view->frame->outputs)
                if (!output.surface && !output.world)
                    workspace_views.insert_or_assign(
                        output.geometry.camera, fit_canvas_workspace(output.geometry.projection));
            seed_world_workspace_views(*view->frame);
        }
        return apply_workspace(view->generation) ? 1 : 0;
    }
    if (std::string_view(action) == "frame") {
        workspace_zoom_targets.clear();
        workspace_orbit_targets.clear();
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
            if (selected_model_node && output.world) {
                fitted.reset();
                if (const auto* node = selected_node(*stage))
                    fitted = frame_world_model_selection(output.world->geometry, node->occurrence,
                                                         *selected_model_node);
            }
            if (fitted) {
                workspace_views.insert_or_assign(output.geometry.camera, std::move(*fitted));
                if (output.world) {
                    std::optional<Vec3> center;
                    if (selected_model_node) {
                        if (const auto* node = selected_node(*stage);
                            node && node->occurrence != output.geometry.camera)
                            center = world_model_selection_center(
                                output.world->geometry, node->occurrence, *selected_model_node);
                    }
                    if (!center)
                        center = world_selection_center(
                            *stage, output.world->geometry, selected_addresses,
                            frame->ambient_samples.eval.visibility, output.geometry.camera);
                    if (center)
                        workspace_orbit_targets.insert_or_assign(output.geometry.camera, *center);
                }
            } else if (selected_addresses.empty()) {
                workspace_views.erase(output.geometry.camera);
            }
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
        const auto stage =
            it->world && frame->snapshot
                ? std::ranges::find_if(frame->snapshot->stages,
                                       [&](const auto& s) { return s.key == it->geometry.stage; })
                : frame->snapshot->stages.end();
        const bool has_world_stage =
            it->world && frame->snapshot && stage != frame->snapshot->stages.end();
        const auto scene_orbit_center = [&]() -> std::optional<Vec3> {
            if (!has_world_stage)
                return std::nullopt;
            return world_selection_center(*stage, it->world->geometry, {},
                                          frame->ambient_samples.eval.visibility, camera);
        };
        std::optional<Vec3> selection_target;
        if (has_world_stage && !selected_addresses.empty()) {
            if (selected_model_node) {
                if (const auto* node = selected_node(*stage); node && node->occurrence != camera)
                    selection_target = world_model_selection_center(
                        it->world->geometry, node->occurrence, *selected_model_node);
            }
            if (!selection_target)
                selection_target =
                    world_selection_center(*stage, it->world->geometry, selected_addresses,
                                           frame->ambient_samples.eval.visibility, camera);
        }
        std::optional<Vec3> orbit_target;
        if (selection_target) {
            orbit_target = selection_target;
        } else if (const auto saved = workspace_orbit_targets.find(camera);
                   saved != workspace_orbit_targets.end()) {
            orbit_target = saved->second;
        } else {
            orbit_target = scene_orbit_center();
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
                // A pause only retires the smoothing controller. Reuse the
                // camera's reference target for later bursts so reversing a
                // distant dolly has the same distance scale as zooming out.
                if (it->world) {
                    std::optional<Vec3> zoom_target = selection_target;
                    if (!zoom_target) {
                        if (const auto saved_zoom = workspace_zoom_targets.find(camera);
                            saved_zoom != workspace_zoom_targets.end()) {
                            zoom_target = saved_zoom->second;
                        } else if (orbit_target) {
                            zoom_target = orbit_target;
                        } else {
                            const auto matrices = core::camera_matrices(candidate.projection,
                                                                        candidate.world, viewport);
                            const auto pose =
                                matrices ? core::inverse_affine(matrices->view) : std::nullopt;
                            if (!pose)
                                return 0;
                            zoom_target = core::transform_point(*pose, {0, 0, -10});
                        }
                    }
                    orbit_target = zoom_target;
                    workspace_zoom_targets.insert_or_assign(camera, *zoom_target);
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
        if (it->world &&
            (operation == WorkspaceCameraAction::Orbit ||
             operation == WorkspaceCameraAction::Look || operation == WorkspaceCameraAction::Fly)) {
            // Free 3D navigation switches an authored orthographic-3d camera to a
            // framing-matched perspective workspace camera; Reset restores authored ortho.
            if (!ensure_perspective_workspace(candidate, it->geometry.viewport, orbit_target))
                return 0;
        }
        std::optional<Vec3> before_eye;
        if (it->world) {
            if (const auto matrices = core::camera_matrices(candidate.projection, candidate.world,
                                                            it->geometry.viewport)) {
                if (const auto pose = core::inverse_affine(matrices->view))
                    before_eye = Vec3{(*pose)[12], (*pose)[13], (*pose)[14]};
            }
        }
        if (!navigate_workspace(candidate, it->geometry.viewport, operation, {dx, dy, dz},
                                orbit_target, *point))
            return 0;
        // Explicit non-wheel navigation establishes a new camera context.
        workspace_zoom_targets.erase(camera);
        if (it->world) {
            const Vec3 after_eye{candidate.world[12], candidate.world[13], candidate.world[14]};
            if (operation == WorkspaceCameraAction::Orbit) {
                if (orbit_target)
                    workspace_orbit_targets.insert_or_assign(camera, *orbit_target);
            } else if ((operation == WorkspaceCameraAction::Pan ||
                        operation == WorkspaceCameraAction::Fly) &&
                       before_eye) {
                const Vec3 delta_eye{after_eye.x - before_eye->x, after_eye.y - before_eye->y,
                                     after_eye.z - before_eye->z};
                if (const auto base = orbit_target)
                    workspace_orbit_targets.insert_or_assign(
                        camera,
                        Vec3{base->x + delta_eye.x, base->y + delta_eye.y, base->z + delta_eye.z});
            } else if (operation == WorkspaceCameraAction::Look && before_eye && orbit_target) {
                const Vec3 diff{orbit_target->x - before_eye->x, orbit_target->y - before_eye->y,
                                orbit_target->z - before_eye->z};
                const float dist =
                    std::max(.01f, std::sqrt(diff.x * diff.x + diff.y * diff.y + diff.z * diff.z));
                const Vec3 forward = core::transform_vector(candidate.world, {0, 0, -1});
                workspace_orbit_targets.insert_or_assign(
                    camera, Vec3{after_eye.x + forward.x * dist, after_eye.y + forward.y * dist,
                                 after_eye.z + forward.z * dist});
            }
        }
        workspace_views.insert_or_assign(camera, std::move(candidate));
        return apply_workspace(view->generation) ? 1 : 0;
    }
    return 0;
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_project_canvas_point(float x, float y)
{
    if (!g_engine || !configured_generation)
        return "";
    if (const auto metrics = EngineTooling::focused_camera_preview_metrics(*g_engine);
        metrics && camera_preview.hit({x, y}, metrics->viewport, metrics->authored))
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
        result_json = core::json_access::dump(Json::array({projected->x, projected->y}));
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
    auto remaining_triangles = model_pick_triangle_cap;
    for (auto output = frame->outputs.rbegin(); output != frame->outputs.rend(); ++output) {
        if (output->surface || !output->geometry.viewport.contains(*point))
            continue;
        const auto pick_output = make_pick_output(*frame, *output, true);
        const auto* hit_node = pick_viewport_output(
            snapshot, pick_output, {0, 0, frame->viewport.width, frame->viewport.height}, *point,
            &remaining_triangles);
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
        if (selected_model_node) {
            if (!already_selected || !output->world || !overlay.writable(*stage, *node))
                return 0;
            const auto handle =
                world_handle_hit(*stage, *output, *point, frame->ambient_samples.eval);
            if (!handle) {
                if (hit_node)
                    return 0;
                continue;
            }
            if (!overlay.begin_model_move(*stage, *node, output->world->geometry,
                                          frame->ambient_samples.eval, *selected_model_node, *point,
                                          view->generation, *handle))
                return 0;
            preserve_workspace_views(*frame);
            generation = view->generation;
            return 5;
        }
        if (already_selected && output->world && selected_addresses.size() == 1 &&
            overlay.writable(*stage, *node) &&
            (operation.tool == EditTool::Select || operation.tool == EditTool::Move)) {
            const auto ui = EngineTooling::focused_stage_reference_per_logical_pixel(*g_engine);
            const auto effects =
                overlay.effect_handles(*stage, output->world->geometry, *node, view->generation, ui,
                                       &frame->ambient_samples.eval);
            if (const auto hit = overlay.hit_effect_handle(effects, *point, 8 * ui);
                hit &&
                overlay.begin_effect_drag(*stage, output->world->geometry, node->occurrence, *point,
                                          *hit, view->generation, &frame->ambient_samples.eval)) {
                preserve_workspace_views(*frame);
                generation = view->generation;
                return 6;
            }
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
            !pivot_edit) {
            const auto effects =
                overlay.effect_handles(*stage, output->geometry, *node, view->generation, ui,
                                       &frame->ambient_samples.eval);
            if (const auto hit =
                    overlay.hit_effect_handle(effects, *point, canvas_pick_radius(8, ui));
                hit &&
                overlay.begin_effect_drag(*stage, output->geometry, node->occurrence, *point, *hit,
                                          view->generation, &frame->ambient_samples.eval)) {
                preserve_workspace_views(*frame);
                generation = view->generation;
                return 6;
            }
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
    auto remaining_triangles = model_pick_triangle_cap;
    for (auto output = frame->outputs.rbegin(); output != frame->outputs.rend(); ++output) {
        if (output->surface || !output->geometry.viewport.contains(*point))
            continue;
        const auto pick_output = make_pick_output(*frame, *output, true);
        const auto* hit = pick_viewport_output(
            *frame->snapshot, pick_output, {0, 0, frame->viewport.width, frame->viewport.height},
            *point, &remaining_triangles);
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
    result_json =
        core::json_access::dump(Json::object({{"handle", readout->handle},
                                              {"deltaSummary", readout->delta_summary},
                                              {"localFallback", readout->local_fallback}}));
    return result_json.c_str();
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_update(float x, float y, unsigned modifiers)
{
    if (!update(x, y, modifiers))
        return "";
    if (const auto effect = overlay.effect_sample(*generation))
        return effect_json(*effect);
    if (const auto bounds = overlay.bounds_sample(*generation))
        return bounds_json(*bounds);
    if (active_group)
        return group_json(overlay.group_samples(*generation));
    if (const auto key = overlay.active_model_key()) {
        const auto sample = overlay.active_model_commit();
        if (!sample)
            return "";
        result_json = core::json_access::dump(Json::object(
            {{"kind", "model-node"}, {"key", *key}, {"transform", sample_value(*sample)}}));
        return result_json.c_str();
    }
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
    if (overlay.editing_effect()) {
        const auto effect = overlay.promote_effect(overlay_id, *generation);
        if (!effect) {
            cancel();
            return "";
        }
        generation.reset();
        return effect_json(*effect);
    }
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
    const auto model_key = overlay.active_model_key();
    const auto model_commit = overlay.active_model_commit();
    const auto sample = overlay.promote(overlay_id, *generation);
    if (!sample) {
        cancel();
        return "";
    }
    generation.reset();
    if (model_key && model_commit) {
        result_json =
            core::json_access::dump(Json::object({{"kind", "model-node"},
                                                  {"key", *model_key},
                                                  {"transform", sample_value(*model_commit)}}));
        return result_json.c_str();
    }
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
        // Model and effect gestures retire through the full focused-document publication.
        // The Stage-only transform delta cannot retire their visual samples.
        if (!overlay.displayed_model_samples(view->generation).empty() ||
            !overlay.displayed_parameter_samples(view->generation).empty())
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

EMSCRIPTEN_KEEPALIVE int noveltea_preview_apply_stage_transient_patch(const char* encoded)
{
    if (!g_engine || !encoded)
        return 0;
    auto decoded = core::editor::decode_stage_transient_patch_request_text(encoded);
    return decoded && EngineTooling::apply_stage_transient_patch(*g_engine, decoded.value()) ? 1
                                                                                             : 0;
}

EMSCRIPTEN_KEEPALIVE int noveltea_preview_clear_stage_transient_patch(const char* encoded)
{
    if (!g_engine || !encoded)
        return 0;
    auto decoded = core::editor::decode_stage_transient_clear_request_text(encoded);
    return decoded && EngineTooling::clear_stage_transient_patch(*g_engine, decoded.value()) ? 1
                                                                                             : 0;
}

EMSCRIPTEN_KEEPALIVE int noveltea_preview_set_focused_controller_mode(const char* encoded)
{
    if (!g_engine || !encoded)
        return 0;
    auto decoded = core::editor::decode_focused_controller_request_text(encoded);
    return decoded && EngineTooling::set_focused_controller_mode(*g_engine, decoded.value()) ? 1
                                                                                             : 0;
}

EMSCRIPTEN_KEEPALIVE int noveltea_preview_set_focused_audio_audition(const char* encoded)
{
    using Action = core::editor::FocusedAudioAction;
    if (!g_engine || !encoded)
        return 0;
    auto message = core::json_access::parse(encoded);
    if (!message || !message->is_object() || message->size() > 4)
        return 0;
    const auto action_text = core::json_access::member_as<std::string>(*message, "action");
    if (action_text == "stop") {
        EngineTooling::stop_focused_audio_audition(*g_engine);
        return 1;
    }
    const auto actions =
        std::array{std::pair{"play", Action::Play}, std::pair{"solo-source", Action::SoloSource},
                   std::pair{"solo-video", Action::SoloVideo},
                   std::pair{"trigger", Action::Trigger}, std::pair{"restart", Action::Restart}};
    const auto action = std::ranges::find_if(
        actions, [&](const auto& choice) { return action_text == choice.first; });
    const auto generation = core::json_access::member_as<std::uint64_t>(*message, "generation");
    const auto camera = core::json_access::member_as<std::string>(*message, "camera");
    if (action == actions.end() || !generation || !camera ||
        (*camera != "authored" && *camera != "workspace"))
        return 0;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    if (!view || !view->frame->snapshot)
        return 0;
    std::optional<core::StageOccurrenceId> occurrence;
    if (action->second != Action::Play) {
        const auto* path = core::json_access::member(*message, "nodePath");
        if (!path)
            return 0;
        const auto address = parse_address(core::json_access::dump(*path).c_str(),
                                           view->composition_owner.has_value());
        if (!address)
            return 0;
        for (const auto& stage : view->frame->snapshot->stages) {
            const auto node = std::ranges::find_if(
                stage.nodes, [&](const auto& node) { return node.key.address == *address; });
            if (node != stage.nodes.end()) {
                occurrence = node->occurrence;
                break;
            }
        }
        if (!occurrence)
            return 0;
    }
    core::StageViewOverrides views;
    if (*camera == "workspace" && !view->frame->workspace_viewport && retained_workspace &&
        retained_workspace->project == view->project_instance_id &&
        retained_workspace->record == view->record_id &&
        retained_workspace->generation == view->generation)
        views = retained_workspace->views;
    return EngineTooling::set_focused_audio_audition(*g_engine, *generation, action->second,
                                                     occurrence, *camera == "workspace",
                                                     std::move(views))
               ? 1
               : 0;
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
    const auto ids = core::json_access::parse(retired);
    if (!ids || !ids->is_array() || ids->size() > 8192)
        return 0;
    std::vector<std::string> retired_ids;
    retired_ids.reserve(ids->size());
    for (const auto& id : ids->array_range()) {
        auto value = core::json_access::get<std::string>(id);
        if (!value)
            return 0;
        retired_ids.push_back(std::move(*value));
    }
    if (!overlay.rebind(*view->frame->snapshot, *configured_generation, view->generation,
                        retired_ids))
        return 0;
    if (*configured_generation != view->generation)
        selected_model_node.reset();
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
    std::erase_if(workspace_zoom_targets,
                  [&](const auto& item) { return !workspace_views.contains(item.first); });
    std::erase_if(workspace_orbit_targets,
                  [&](const auto& item) { return !workspace_views.contains(item.first); });
    if (!apply_workspace(view->generation) ||
        !EngineTooling::set_focused_stage_overlay(*g_engine, view->generation, workspace_lease,
                                                  selection_overlay, world_overlay_frame))
        return 0;
    // A seek can publish the same revision again under a new generation.
    if (inspection_request && inspection_request->revision == view->revision)
        (void)EngineTooling::set_focused_stage_inspection(*g_engine, view->generation,
                                                          *inspection_request);
    return 1;
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_inspection_set(const char* encoded)
{
    if (!g_engine || !encoded)
        return nullptr;
    auto decoded = core::editor::decode_stage_viewport_inspection_request_text(encoded);
    if (!decoded)
        return nullptr;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    if (!view || !view->frame)
        return nullptr;
    const auto& req = decoded.value();
    if (req.project_instance_id != view->project_instance_id || req.record_id != view->record_id ||
        req.revision != view->revision)
        return nullptr;
    if (req.request_seq <= last_inspection_seq)
        return nullptr;
    if (!EngineTooling::set_focused_stage_inspection(*g_engine, view->generation, req))
        return nullptr;
    inspection_request = req;
    last_inspection_seq = req.request_seq;
    auto snapshot = editor_inspection::build_stage_viewport_inspection_snapshot(
        *view->frame, *inspection_request, view->composition_owner.has_value(),
        EngineTooling::renderer(*g_engine).hdr_capability(),
        EngineTooling::focused_audio_acoustics(*g_engine),
        [](const core::MountedStageNode& node, bool video) {
            return EngineTooling::focused_audio_state(*g_engine, node, video);
        });
    snapshot.output = EngineTooling::focused_stage_output_report(*g_engine, *inspection_request);
    result_json = core::editor::encode_stage_viewport_inspection_snapshot_text(snapshot);
    return result_json.c_str();
}

EMSCRIPTEN_KEEPALIVE void noveltea_viewport_inspection_clear()
{
    inspection_request.reset();
    if (g_engine)
        EngineTooling::clear_focused_stage_inspection(*g_engine);
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_inspection_snapshot()
{
    if (!g_engine)
        return nullptr;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    if (!view || !view->frame)
        return nullptr;
    core::editor::StageViewportInspectionRequest effective;
    if (inspection_request &&
        inspection_request->project_instance_id == view->project_instance_id &&
        inspection_request->record_id == view->record_id &&
        inspection_request->revision == view->revision) {
        effective = *inspection_request;
    } else {
        effective.project_instance_id = view->project_instance_id;
        effective.record_id = view->record_id;
        effective.revision = view->revision;
        effective.request_seq = last_inspection_seq;
    }
    auto snapshot = editor_inspection::build_stage_viewport_inspection_snapshot(
        *view->frame, effective, view->composition_owner.has_value(),
        EngineTooling::renderer(*g_engine).hdr_capability(),
        EngineTooling::focused_audio_acoustics(*g_engine),
        [](const core::MountedStageNode& node, bool video) {
            return EngineTooling::focused_audio_state(*g_engine, node, video);
        });
    snapshot.output = EngineTooling::focused_stage_output_report(*g_engine, effective);
    result_json = core::editor::encode_stage_viewport_inspection_snapshot_text(snapshot);
    return result_json.c_str();
}

} // extern "C"
