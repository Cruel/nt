#include "viewport_edit_overlay.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/engine_tooling.hpp"
#include "noveltea/stage_presentation.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <emscripten/emscripten.h>
#include <nlohmann/json.hpp>

namespace noveltea::editor_preview {
extern Engine* g_engine;

namespace {
ViewportEditOverlay overlay;
std::optional<std::uint64_t> generation;
std::string result_json;
core::StageViewOverrides workspace_views;
std::string workspace_project, workspace_record;
std::optional<core::StageNodeAddress> selected_address;
std::optional<std::uint64_t> configured_generation;
EditOperation selected_operation;

std::optional<EditOperation> parse_operation(const char* tool, const char* axis)
{
    const std::string_view t = tool ? tool : "move", a = axis ? axis : "free";
    if ((t != "move" && t != "rotate" && t != "scale") ||
        (a != "free" && a != "x" && a != "y" && a != "z"))
        return std::nullopt;
    return EditOperation{t == "rotate"  ? EditTool::Rotate
                         : t == "scale" ? EditTool::Scale
                                        : EditTool::Move,
                         a == "x"   ? EditAxis::X
                         : a == "y" ? EditAxis::Y
                         : a == "z" ? EditAxis::Z
                                    : EditAxis::Free};
}

std::optional<core::StageNodeAddress> parse_address(const char* json)
{
    if (!json)
        return std::nullopt;
    const auto path = nlohmann::json::parse(json, nullptr, false);
    if (!path.is_array() || path.size() > core::max_stage_node_depth)
        return std::nullopt;
    core::StageNodeAddress address;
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

void line(QuadBatch& batch, Vec2 a, Vec2 b, Color color, Rect clip)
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
    const Vec2 normal{-dy / length * 1.5f, dx / length * 1.5f};
    QuadCommand quad;
    quad.color = color;
    quad.affine_corners = std::array<Vec2, 4>{{{a.x + normal.x, a.y + normal.y},
                                               {b.x + normal.x, b.y + normal.y},
                                               {b.x - normal.x, b.y - normal.y},
                                               {a.x - normal.x, a.y - normal.y}}};
    quad.rect = {a.x, a.y, std::max(1.0f, std::abs(dx)), std::max(1.0f, std::abs(dy))};
    batch.draw(std::move(quad));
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
    const auto point = core::transform_point(pose->transform.world, pose->transform.local.pivot);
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

struct AxisHandle {
    EditAxis axis;
    Vec2 tip;
    Color color;
};
std::vector<AxisHandle> axis_handles(const RealizedStageOutput& output,
                                     const core::MountedStageNode& node, Vec2 center,
                                     EditOperation operation)
{
    const auto& evaluated =
        output.world ? output.world->geometry.evaluated_nodes : output.geometry.evaluated_nodes;
    const auto pose = std::ranges::find_if(
        evaluated, [&](const auto& p) { return p.occurrence == node.occurrence; });
    if (pose == evaluated.end())
        return {};
    const auto origin = core::transform_point(pose->transform.world, pose->transform.local.pivot);
    std::vector<AxisHandle> handles;
    const std::array axes{EditAxis::X, EditAxis::Y, EditAxis::Z};
    const std::array colors{Color{1, .3f, .3f, 1}, Color{.3f, 1, .4f, 1}, Color{.35f, .6f, 1, 1}};
    for (int i = 0; i < 3; ++i) {
        const auto axis = axes[i];
        if (!output.world && (operation.tool == EditTool::Rotate ? i != 2 : i == 2))
            continue;
        if (operation.axis != EditAxis::Free && operation.axis != axis)
            continue;
        Vec3 direction{i == 0 ? 1.0f : 0, i == 1 ? 1.0f : 0, i == 2 ? 1.0f : 0};
        if (operation.tool != EditTool::Move)
            direction = core::transform_vector(pose->transform.world, direction);
        const auto length = std::sqrt(direction.x * direction.x + direction.y * direction.y +
                                      direction.z * direction.z);
        if (!std::isfinite(length) || length < 1e-6f)
            continue;
        const Vec3 endpoint{origin.x + direction.x / length, origin.y + direction.y / length,
                            origin.z + direction.z / length};
        std::optional<Vec2> projected;
        if (output.world)
            projected = project_world_point(output.world->geometry, endpoint);
        else if (auto view = core::canvas_view_matrix(
                     output.geometry.projection, output.geometry.camera_world,
                     output.geometry.viewport, node.canvas.zpos, node.canvas.zzoom)) {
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
        handles.push_back({axis, {center.x + dx * 42, center.y + dy * 42}, colors[i]});
    }
    return handles;
}

std::optional<EditAxis> hit_axis(const RealizedStageOutput& output,
                                 const core::MountedStageNode& node, Vec2 center, Vec2 pointer,
                                 EditOperation operation)
{
    std::optional<EditAxis> result;
    float nearest = 14;
    for (const auto& handle : axis_handles(output, node, center, operation)) {
        const auto distance = std::hypot(handle.tip.x - pointer.x, handle.tip.y - pointer.y);
        if (distance < nearest) {
            nearest = distance;
            result = handle.axis;
        }
    }
    return result;
}

QuadBatch selection_overlay(const RealizedStageFrame& frame)
{
    QuadBatch batch;
    if (!selected_address || !frame.snapshot)
        return batch;
    for (const auto& output : frame.outputs) {
        if (output.surface)
            continue;
        const auto stage = std::ranges::find_if(
            frame.snapshot->stages, [&](const auto& s) { return s.key == output.geometry.stage; });
        if (stage == frame.snapshot->stages.end())
            continue;
        const auto* node = selected_node(*stage);
        if (!node)
            continue;
        const bool writable = node->key.address.composition_instances.empty() &&
                              std::holds_alternative<core::StageId>(node->authored.record);
        const Color color = writable ? Color{.25f, .8f, 1, 1} : Color{1, .72f, .2f, 1};
        const auto viewport = output.geometry.viewport;
        if (output.world) {
            const auto& geometry = output.world->geometry;
            for (const auto& draw : geometry.draws) {
                if (draw.node != node->occurrence)
                    continue;
                Vec3 min, max;
                if (const auto* r = std::get_if<Rect>(&draw.shape)) {
                    min = {r->x, r->y, 0};
                    max = {r->x + r->width, r->y + r->height, 0};
                } else {
                    const auto& box = std::get<core::InputBox>(draw.shape);
                    min = box.minimum;
                    max = box.maximum;
                }
                std::array<std::optional<Vec2>, 8> corners;
                for (int i = 0; i < 8; ++i)
                    corners[i] = project_world_point(
                        geometry, core::transform_point(draw.world, {i & 1 ? max.x : min.x,
                                                                     i & 2 ? max.y : min.y,
                                                                     i & 4 ? max.z : min.z}));
                for (int i = 0; i < 8; ++i)
                    for (int bit : {1, 2, 4}) {
                        const int j = i ^ bit;
                        if (j > i && corners[i] && corners[j])
                            line(batch, *corners[i], *corners[j], color, viewport);
                    }
            }
        } else
            for (const auto& draw : output.geometry.sprites) {
                if (draw.node != node->occurrence)
                    continue;
                for (int i = 0; i < 4; ++i)
                    line(batch, draw.corners[i], draw.corners[(i + 1) % 4], color, viewport);
            }
        if (const auto center = node_handle(*stage, output, *node);
            center && viewport.contains(*center)) {
            line(batch, {center->x - 12, center->y}, {center->x + 12, center->y}, color, viewport);
            line(batch, {center->x, center->y - 12}, {center->x, center->y + 12}, color, viewport);
            if (writable) {
                batch.draw_colored_quad({center->x - 4, center->y - 4, 8, 8}, color);
                for (const auto& handle :
                     axis_handles(output, *node, *center, selected_operation)) {
                    if (selected_operation.tool == EditTool::Rotate) {
                        // Rotation ring in screen space, with the axis-specific grab handle.
                        for (int i = 0; i < 24; ++i) {
                            const auto a = i * 6.2831853f / 24, b = (i + 1) * 6.2831853f / 24;
                            const Color ring{handle.color.r, handle.color.g, handle.color.b, .45f};
                            line(batch,
                                 {center->x + 42 * std::cos(a), center->y + 42 * std::sin(a)},
                                 {center->x + 42 * std::cos(b), center->y + 42 * std::sin(b)}, ring,
                                 viewport);
                        }
                    } else
                        line(batch, *center, handle.tip, handle.color, viewport);
                    if (viewport.contains(handle.tip))
                        batch.draw_colored_quad({handle.tip.x - 5, handle.tip.y - 5, 10, 10},
                                                handle.color);
                }
            }
        }
    }
    return batch;
}

bool apply_workspace(std::uint64_t current)
{
    if (!g_engine)
        return false;
    return EngineTooling::set_focused_stage_samples(
        *g_engine, current, overlay.displayed_samples(current), workspace_views);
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
    if (clear_released)
        overlay.clear();
    else
        overlay.cancel();
    generation.reset();
    if (g_engine) {
        const auto view = EngineTooling::focused_stage_view(*g_engine);
        if (view && view->project_instance_id == workspace_project &&
            view->record_id == workspace_record) {
            if (configured_generation != view->generation)
                workspace_views = EngineTooling::focused_stage_workspace_views(*g_engine);
            if (!workspace_views.empty() || !overlay.displayed_samples(view->generation).empty())
                (void)apply_workspace(view->generation);
            else
                EngineTooling::clear_focused_stage_samples(*g_engine);
        } else {
            workspace_views.clear();
            EngineTooling::clear_focused_stage_samples(*g_engine);
        }
    }
}

const char* sample_json(const core::TransformOverride& sample)
{
    const auto vec = [](Vec3 value) { return nlohmann::json::array({value.x, value.y, value.z}); };
    nlohmann::json result = nlohmann::json::object();
    if (sample.position)
        result["position"] = vec(*sample.position);
    if (sample.rotation)
        result["rotationDeg"] = vec(authored_euler(*sample.rotation));
    if (sample.scale)
        result["scale"] = vec(*sample.scale);
    result_json = result.dump();
    return result_json.c_str();
}

bool update(float x, float y)
{
    if (!g_engine || !generation || !overlay.dragging())
        return false;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    if (!view || !point || view->generation != *generation ||
        !overlay.update(*point, *generation) || !apply_workspace(*generation)) {
        cancel();
        return false;
    }
    return true;
}
} // namespace
} // namespace noveltea::editor_preview

using namespace noveltea;
using namespace noveltea::editor_preview;

extern "C" {

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_configure(const char* project, const char* record,
                                                          const char* revision,
                                                          const char* selection, const char* tool,
                                                          const char* axis)
{
    if (!g_engine)
        return 0;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const bool same = view && project && record && workspace_project == project &&
                      workspace_record == record && configured_generation == view->generation;
    cancel(!same);
    EngineTooling::clear_focused_stage_overlay(*g_engine);
    configured_generation.reset();
    selected_address.reset();
    if (!project || !*project) {
        EngineTooling::clear_focused_stage_samples(*g_engine);
        return 1;
    }
    if (!view || !record || !revision || view->project_instance_id != project ||
        view->record_id != record || view->revision != revision)
        return 0;
    auto operation = parse_operation(tool, axis);
    if (!operation)
        return 0;
    selected_operation = *operation;
    workspace_views = EngineTooling::focused_stage_workspace_views(*g_engine);
    workspace_project = project;
    workspace_record = record;
    // Keep camera navigation across selection changes and transform commits
    // when the native Camera occurrence itself is still present.
    std::erase_if(workspace_views, [&](const auto& item) {
        return std::ranges::none_of(view->frame->outputs, [&](const auto& output) {
            return output.geometry.camera == item.first;
        });
    });
    selected_address = parse_address(selection);
    configured_generation = view->generation;
    if (!workspace_views.empty() || !overlay.displayed_samples(view->generation).empty())
        (void)apply_workspace(view->generation);
    return EngineTooling::set_focused_stage_overlay(*g_engine, view->generation, selection_overlay)
               ? 1
               : 0;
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
        outputs.push_back({output.geometry, output.world ? &output.world->geometry : nullptr,
                           static_cast<bool>(output.surface)});
    if (const auto* node =
            pick_viewport_node(*frame->snapshot, outputs,
                               {0, 0, frame->viewport.width, frame->viewport.height}, *point)) {
        for (const auto& segment : node->key.address.composition_instances) {
            for (const auto& id : segment)
                path.push_back(id.text());
            path.push_back("composition:");
        }
        for (const auto& id : node->key.address.terminal)
            path.push_back(id.text());
    }
    result_json = path.dump();
    return result_json.c_str();
}

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_camera(const char* action, float x, float y, float dx,
                                                  float dy, float dz)
{
    if (!g_engine || !configured_generation || overlay.dragging() || !action)
        return 0;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    if (!view || view->generation != *configured_generation)
        return 0;
    if (std::string_view(action) == "reset") {
        workspace_views.clear();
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
        if (!navigate_workspace(candidate, it->geometry.viewport, operation, {dx, dy, dz},
                                orbit_target))
            return 0;
        workspace_views.insert_or_assign(camera, std::move(candidate));
        return apply_workspace(view->generation) ? 1 : 0;
    }
    return 0;
}

EMSCRIPTEN_KEEPALIVE int noveltea_viewport_edit_begin(const char* project, const char* record,
                                                      const char* revision, const char* path_json,
                                                      float x, float y, const char* tool,
                                                      const char* axis)
{
    if (!g_engine || overlay.dragging() || !project || !record || !revision || !path_json)
        return 0;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    const auto point = EngineTooling::focused_stage_reference_point(*g_engine, {x, y});
    if (!view || !point || configured_generation != view->generation ||
        view->project_instance_id != project || view->record_id != record ||
        view->revision != revision)
        return 0;
    const auto path = nlohmann::json::parse(path_json, nullptr, false);
    if (!path.is_array() || path.empty() || path.size() > core::max_stage_node_depth)
        return 0;
    core::StageNodePath ids;
    for (const auto& segment : path) {
        const auto value = core::json_access::get<std::string>(segment);
        if (!value)
            return 0;
        auto id = core::StageNodeId::create(*value);
        if (!id)
            return 0;
        ids.push_back(std::move(id).value());
    }
    const auto* frame = EngineTooling::focused_stage_sampled_frame(*g_engine);
    if (!frame)
        return 0;
    const auto& snapshot = *frame->snapshot;
    const auto parsed = parse_operation(tool, axis);
    if (!parsed)
        return 0;
    const bool already_selected = selected_address &&
                                  selected_address->composition_instances.empty() &&
                                  selected_address->terminal == ids;
    auto operation = *parsed;
    // Choose the topmost visible viewport at the pointer, not an occluded one.
    for (auto output = frame->outputs.rbegin(); output != frame->outputs.rend(); ++output) {
        if (output->surface || !output->geometry.viewport.contains(*point))
            continue;
        const auto stage = std::ranges::find_if(snapshot.stages, [&](const auto& item) {
            return item.key == output->geometry.stage && item.stage.text() == record;
        });
        if (stage == snapshot.stages.end())
            return 0;
        const auto node = std::ranges::find_if(stage->nodes, [&](const auto& item) {
            return item.key.address.composition_instances.empty() && item.authored.path == ids &&
                   std::holds_alternative<core::StageId>(item.authored.record);
        });
        if (node == stage->nodes.end())
            return 0;
        const auto handle = already_selected ? node_handle(*stage, *output, *node) : std::nullopt;
        const auto axis_hit =
            handle ? hit_axis(*output, *node, *handle, *point, operation) : std::nullopt;
        if (axis_hit)
            operation.axis = *axis_hit;
        const ViewportPickOutput pick_output{
            output->geometry, output->world ? &output->world->geometry : nullptr, false};
        const auto* hit_node =
            pick_viewport_node(snapshot, std::span{&pick_output, 1},
                               {0, 0, frame->viewport.width, frame->viewport.height}, *point);
        const bool handle_hit =
            axis_hit || (handle && std::hypot(handle->x - point->x, handle->y - point->y) < 16);
        if (!handle_hit && !hit_node)
            continue;
        if (!handle_hit && hit_node != &*node)
            return 0;
        if (output->world) {
            const auto& geometry = output->world->geometry;
            if (!overlay.begin_world_move(*stage, geometry, node->occurrence, *point,
                                          view->generation, operation))
                return 0;
            selected_address = node->key.address;
            preserve_workspace_views(*frame);
            generation = view->generation;
            return 1;
        }
        // The first vertical slice grabs a selected visual by its exact
        // projected quad. No browser-side geometry reconstruction is needed.
        if (!overlay.begin_canvas_move(*stage, output->geometry, node->occurrence, *point,
                                       view->generation, operation))
            return 0;
        selected_address = node->key.address;
        preserve_workspace_views(*frame);
        generation = view->generation;
        return 1;
    }
    return 0;
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_update(float x, float y)
{
    if (!update(x, y))
        return "";
    const auto samples = overlay.samples(*generation);
    return sample_json(samples.begin()->second);
}

EMSCRIPTEN_KEEPALIVE const char* noveltea_viewport_edit_release(float x, float y,
                                                                const char* overlay_id)
{
    if (!overlay_id || !*overlay_id)
        return "";
    if (!update(x, y))
        return "";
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
                                                       const char* revision, const char* retired)
{
    if (!g_engine || !configured_generation || !project || !record || !revision || !retired)
        return 0;
    const auto view = EngineTooling::focused_stage_view(*g_engine);
    if (!view || !view->frame || !view->frame->snapshot || workspace_project != project ||
        workspace_record != record || view->project_instance_id != project ||
        view->record_id != record || view->revision != revision)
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
    configured_generation = view->generation;
    if (overlay.dragging())
        generation = view->generation;
    workspace_views = EngineTooling::focused_stage_workspace_views(*g_engine);
    return apply_workspace(view->generation) && EngineTooling::set_focused_stage_overlay(
                                                    *g_engine, view->generation, selection_overlay)
               ? 1
               : 0;
}

} // extern "C"
