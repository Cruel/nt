#pragma once
#ifndef NOVELTEA_STAGE_VIEWPORT_INSPECTION_HPP
#define NOVELTEA_STAGE_VIEWPORT_INSPECTION_HPP

#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT

#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/stage_presentation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace noveltea::editor_inspection {

[[nodiscard]] inline std::optional<core::StageNodeAddress>
resolve_inspection_address(std::span<const std::string> selection_path, bool standalone_composition)
{
    if (selection_path.empty() || selection_path.size() > core::max_stage_node_depth)
        return std::nullopt;
    core::StageNodeAddress address;
    if (standalone_composition)
        address.composition_instances.push_back(
            {core::StageNodeId::create("preview-instance").value()});
    for (const auto& segment : selection_path) {
        if (segment == "composition:") {
            if (address.terminal.empty())
                return std::nullopt;
            address.composition_instances.push_back(std::move(address.terminal));
            address.terminal.clear();
        } else {
            auto id = core::StageNodeId::create(segment);
            if (!id)
                return std::nullopt;
            address.terminal.push_back(std::move(id).value());
        }
    }
    if (address.terminal.empty())
        return std::nullopt;
    return address;
}

[[nodiscard]] inline const core::MountedStageNode*
find_mounted_node(const core::StageSnapshot& snapshot, const core::StageNodeAddress& address)
{
    for (const auto& stage : snapshot.stages) {
        for (const auto& node : stage.nodes) {
            if (node.key.address == address)
                return &node;
        }
    }
    return nullptr;
}

[[nodiscard]] inline std::set<core::StageOccurrenceId>
collect_subtree_occurrences(const core::StageSnapshot& snapshot, core::StageOccurrenceId root)
{
    std::set<core::StageOccurrenceId> result;
    result.insert(root);
    bool added = true;
    while (added) {
        added = false;
        for (const auto& stage : snapshot.stages) {
            for (const auto& node : stage.nodes) {
                if (node.parent && result.contains(*node.parent) &&
                    !result.contains(node.occurrence)) {
                    result.insert(node.occurrence);
                    added = true;
                }
            }
        }
    }
    return result;
}

[[nodiscard]] inline std::optional<core::ColorMatrix>
solo_channel_color_matrix(core::editor::StageViewportInspectionMode mode) noexcept
{
    using Mode = core::editor::StageViewportInspectionMode;
    switch (mode) {
    case Mode::SoloR:
        return core::ColorMatrix{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    case Mode::SoloG:
        return core::ColorMatrix{0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1};
    case Mode::SoloB:
        return core::ColorMatrix{0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1};
    case Mode::SoloA:
        return core::ColorMatrix{0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1};
    default:
        return std::nullopt;
    }
}

[[nodiscard]] inline std::optional<core::ColorMatrix>
weight_channel_color_matrix(core::editor::StageViewportWeightChannel channel) noexcept
{
    using Channel = core::editor::StageViewportWeightChannel;
    switch (channel) {
    case Channel::All:
        return std::nullopt;
    case Channel::R:
        return core::ColorMatrix{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    case Channel::G:
        return core::ColorMatrix{0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1};
    case Channel::B:
        return core::ColorMatrix{0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1};
    case Channel::A:
        return core::ColorMatrix{0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1};
    }
    return std::nullopt;
}

// Applies `outer` after `inner` on straight RGBA with bias column 4.
[[nodiscard]] inline core::ColorMatrix
compose_color_matrices(const core::ColorMatrix& outer, const core::ColorMatrix& inner) noexcept
{
    core::ColorMatrix result{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t col = 0; col < 4; ++col) {
            float sum = 0.0f;
            for (std::size_t k = 0; k < 4; ++k)
                sum += outer[row * 5 + k] * inner[k * 5 + col];
            result[row * 5 + col] = sum;
        }
        float bias = outer[row * 5 + 4];
        for (std::size_t k = 0; k < 4; ++k)
            bias += outer[row * 5 + k] * inner[k * 5 + 4];
        result[row * 5 + 4] = bias;
    }
    return result;
}

[[nodiscard]] inline std::array<Vec2, 4> quad_corners(const QuadCommand& command) noexcept
{
    if (command.affine_corners)
        return *command.affine_corners;
    const auto& r = command.rect;
    return {Vec2{r.x, r.y}, Vec2{r.x + r.width, r.y}, Vec2{r.x + r.width, r.y + r.height},
            Vec2{r.x, r.y + r.height}};
}

inline void append_overlay_segment(QuadBatch& batch, Vec2 a, Vec2 b, float thickness, Color color)
{
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float length = std::hypot(dx, dy);
    if (!std::isfinite(length) || length < 1e-4f)
        return;
    const float half = std::max(0.5f, thickness * 0.5f);
    const float nx = -dy / length * half;
    const float ny = dx / length * half;
    QuadCommand quad;
    quad.color = color;
    quad.affine_corners = std::array<Vec2, 4>{
        Vec2{a.x + nx, a.y + ny},
        Vec2{b.x + nx, b.y + ny},
        Vec2{b.x - nx, b.y - ny},
        Vec2{a.x - nx, a.y - ny},
    };
    batch.draw(quad);
}

inline void append_overlay_quad_outline(QuadBatch& batch, const std::array<Vec2, 4>& corners,
                                        float thickness, Color color)
{
    for (std::size_t i = 0; i < 4; ++i)
        append_overlay_segment(batch, corners[i], corners[(i + 1) % 4], thickness, color);
}

// Evaluates neutral or displaced grid vertices using the same bilinear basis and
// displacement formulas as `noveltea_deformation.sc`.
inline void append_canvas_grid_wireframe(QuadBatch& batch, const QuadCommand& command, Vec2 origin,
                                         bool displaced, float thickness, Color color)
{
    if (!command.grid)
        return;
    const auto cols = std::max<std::uint16_t>(1, (*command.grid)[0]);
    const auto rows = std::max<std::uint16_t>(1, (*command.grid)[1]);
    const auto corners = quad_corners(command);
    const Vec2 right{corners[1].x - corners[0].x, corners[1].y - corners[0].y};
    const Vec2 down{corners[3].x - corners[0].x, corners[3].y - corners[0].y};
    const auto basis = [&](float fx, float fy) noexcept -> Vec2 {
        return {right.x * fx + down.x * fy, right.y * fx + down.y * fy};
    };
    const bool apply_disp = displaced && command.deformation.has_value();

    const auto vertex = [&](std::uint16_t ix, std::uint16_t iy) -> Vec2 {
        const float u = static_cast<float>(ix) / static_cast<float>(cols);
        const float v = static_cast<float>(iy) / static_cast<float>(rows);
        const float top_x = std::lerp(corners[0].x, corners[1].x, u);
        const float bot_x = std::lerp(corners[3].x, corners[2].x, u);
        const float top_y = std::lerp(corners[0].y, corners[1].y, u);
        const float bot_y = std::lerp(corners[3].y, corners[2].y, u);
        Vec2 p{std::lerp(top_x, bot_x, v), std::lerp(top_y, bot_y, v)};
        if (apply_disp) {
            const auto& draw = *command.deformation;
            Vec2 disp{0.0f, 0.0f};
            if (draw.curve) {
                const auto& curve = *draw.curve;
                const auto row = [&](std::size_t r) noexcept {
                    return curve.rows[r][0] * u + curve.rows[r][1] * v + curve.rows[r][2];
                };
                const Vec2 ax0 = basis(curve.axes[0][0], curve.axes[0][1]);
                const Vec2 ax1 = basis(curve.axes[1][0], curve.axes[1][1]);
                using Kind = core::CurveSample::Kind;
                if (curve.kind == Kind::Wave) {
                    const float w = std::sin(row(0));
                    disp = {ax0.x * w, ax0.y * w};
                } else if (curve.kind == Kind::Bend) {
                    const float along = row(0);
                    const float across = row(1);
                    const float sign = along < 0.0f ? -1.0f : (along > 0.0f ? 1.0f : 0.0f);
                    const float angle =
                        curve.angle * std::pow(std::abs(along), curve.falloff) * sign;
                    const float s = std::sin(angle);
                    const float half_s = std::sin(angle * 0.5f);
                    const float c = 2.0f * half_s * half_s;
                    const float f0 = -along * c - across * s;
                    const float f1 = along * s - across * c;
                    disp = {ax0.x * f0 + ax1.x * f1, ax0.y * f0 + ax1.y * f1};
                } else if (curve.kind == Kind::Ripple) {
                    const float dx = row(0);
                    const float dy = row(1);
                    const float dist = std::hypot(dx, dy);
                    const float t = std::clamp(1.0f - dist * curve.angle, 0.0f, 1.0f);
                    const float env = t * t * (3.0f - 2.0f * t);
                    const float w = std::sin(dist * curve.falloff + curve.phase) * env;
                    const float rx = dist > 1e-5f ? dx / dist : 0.0f;
                    const float ry = dist > 1e-5f ? dy / dist : 0.0f;
                    disp = {(ax0.x * rx + ax1.x * ry) * w, (ax0.y * rx + ax1.y * ry) * w};
                }
            } else if (draw.transform) {
                const auto& tr = *draw.transform;
                float total = 0.0f;
                for (float s : tr.slots)
                    total += s;
                const float norm = std::max(total, 1.0f);
                float fx = 0.0f;
                float fy = 0.0f;
                for (std::size_t s = 0; s < 4; ++s) {
                    const float w = tr.slots[s] / norm;
                    fx += w * (tr.x[0][s] * u + tr.x[1][s] * v + tr.x[2][s]);
                    fy += w * (tr.y[0][s] * u + tr.y[1][s] * v + tr.y[2][s]);
                }
                disp = basis(fx, fy);
            } else {
                const float l = draw.lever[0] * u + draw.lever[1] * v + draw.lever[2];
                const float strength = l * l;
                const Vec2 full_disp = basis(draw.offset.x, draw.offset.y);
                disp = {full_disp.x * strength, full_disp.y * strength};
            }
            p.x += disp.x;
            p.y += disp.y;
        }
        return {p.x + origin.x, p.y + origin.y};
    };

    for (std::uint16_t iy = 0; iy <= rows; ++iy) {
        for (std::uint16_t ix = 0; ix < cols; ++ix)
            append_overlay_segment(batch, vertex(ix, iy), vertex(ix + 1, iy), thickness, color);
    }
    for (std::uint16_t ix = 0; ix <= cols; ++ix) {
        for (std::uint16_t iy = 0; iy < rows; ++iy)
            append_overlay_segment(batch, vertex(ix, iy), vertex(ix, iy + 1), thickness, color);
    }
}

[[nodiscard]] inline Rect compute_canvas_conservative_bounds(const QuadCommand& command,
                                                             float blur_radius = 0.0f) noexcept
{
    const auto corners = quad_corners(command);
    float min_x = corners[0].x;
    float max_x = corners[0].x;
    float min_y = corners[0].y;
    float max_y = corners[0].y;
    for (std::size_t i = 1; i < 4; ++i) {
        min_x = std::min(min_x, corners[i].x);
        max_x = std::max(max_x, corners[i].x);
        min_y = std::min(min_y, corners[i].y);
        max_y = std::max(max_y, corners[i].y);
    }
    float pad_x = std::max(0.0f, blur_radius);
    float pad_y = std::max(0.0f, blur_radius);
    if (command.deformation) {
        const auto& reach = command.deformation->reach;
        pad_x += std::abs(reach.x * (corners[1].x - corners[0].x)) +
                 std::abs(reach.y * (corners[3].x - corners[0].x));
        pad_y += std::abs(reach.x * (corners[1].y - corners[0].y)) +
                 std::abs(reach.y * (corners[3].y - corners[0].y));
    }
    return {min_x - pad_x, min_y - pad_y, (max_x - min_x) + pad_x * 2.0f,
            (max_y - min_y) + pad_y * 2.0f};
}

// Editor-local transform of a copied output list for focused preview inspection.
// Never mutates the committed RealizedStageFrame, gameplay picking, or authored data.
inline void apply_focused_stage_inspection(
    std::vector<RealizedStageOutput>& outputs, const core::StageSnapshot& snapshot,
    const core::editor::StageViewportInspectionRequest& request, bool standalone_composition)
{
    using Mode = core::editor::StageViewportInspectionMode;
    if (request.mode == Mode::Final)
        return;
    const auto address = resolve_inspection_address(request.selection_path, standalone_composition);
    if (!address)
        return;
    const auto* node = find_mounted_node(snapshot, *address);
    if (!node)
        return;
    const auto target = node->occurrence;
    const auto subtree = collect_subtree_occurrences(snapshot, target);
    const auto solo_matrix = solo_channel_color_matrix(request.mode);

    for (auto& output : outputs) {
        // Canvas sprites
        if (!output.batch.commands().empty() &&
            output.batch.commands().size() == output.geometry.sprites.size()) {
            QuadBatch rebuilt;
            const auto& commands = output.batch.commands();
            for (std::size_t i = 0; i < commands.size(); ++i) {
                auto cmd = commands[i];
                const auto occ = output.geometry.sprites[i].node;
                const bool is_target = occ == target;
                const bool in_subtree = subtree.contains(occ);
                if (request.mode == Mode::Unclipped && in_subtree) {
                    cmd.clip.reset();
                } else if (is_target) {
                    if (solo_matrix) {
                        cmd.color_matrix =
                            cmd.color_matrix
                                ? compose_color_matrices(*solo_matrix, *cmd.color_matrix)
                                : *solo_matrix;
                    } else if (request.mode == Mode::VisualMask && cmd.visual_mask) {
                        QuadCommand backing = cmd;
                        backing.texture = {};
                        backing.surface_source.reset();
                        backing.material = {};
                        backing.visual_mask.reset();
                        backing.color_matrix.reset();
                        backing.blend_mode = stage_node_registry::default_blend_mode;
                        backing.premultiplied_texture = false;
                        backing.color = {0.08f, 0.08f, 0.08f, 1.0f};
                        rebuilt.draw(backing);

                        cmd.texture = {};
                        cmd.surface_source.reset();
                        cmd.material = {};
                        cmd.color_matrix.reset();
                        cmd.blend_mode = stage_node_registry::default_blend_mode;
                        cmd.premultiplied_texture = false;
                        cmd.color = {1.0f, 1.0f, 1.0f, 1.0f};
                    } else if (request.mode == Mode::DeformationWeights && cmd.deformation) {
                        cmd.surface_source.reset();
                        cmd.material = {};
                        cmd.visual_mask.reset();
                        cmd.blend_mode = stage_node_registry::default_blend_mode;
                        cmd.premultiplied_texture = false;
                        cmd.color = {1.0f, 1.0f, 1.0f, 1.0f};
                        if (cmd.deformation->weighted && cmd.deformation->weights.valid()) {
                            cmd.texture = cmd.deformation->weights;
                            cmd.uv = {0.0f, 0.0f, 1.0f, 1.0f};
                            cmd.color_matrix = weight_channel_color_matrix(request.weight_channel);
                        } else {
                            cmd.texture = {};
                            cmd.color_matrix.reset();
                        }
                    } else if (request.mode == Mode::CompositingBypass) {
                        cmd.visual_mask.reset();
                        cmd.color_matrix.reset();
                        cmd.blend_mode = stage_node_registry::default_blend_mode;
                        cmd.color.a = 1.0f;
                    }
                }
                rebuilt.draw(cmd);
            }
            output.batch = std::move(rebuilt);
        }

        // Flattened Canvas groups
        for (auto& group : output.groups) {
            if (request.mode == Mode::Unclipped && subtree.contains(group.node)) {
                group.composite.clip.reset();
                continue;
            }
            if (group.node != target)
                continue;
            if (solo_matrix) {
                group.composite.color_matrix =
                    group.composite.color_matrix
                        ? compose_color_matrices(*solo_matrix, *group.composite.color_matrix)
                        : *solo_matrix;
            } else if (request.mode == Mode::VisualMask && group.composite.visual_mask) {
                group.blur_radius = 0.0f;
                group.composite.surface_source.reset();
                group.composite.texture = {};
                group.composite.material = {};
                group.composite.color_matrix.reset();
                group.composite.blend_mode = stage_node_registry::default_blend_mode;
                group.composite.premultiplied_texture = false;
                group.composite.color = {1.0f, 1.0f, 1.0f, 1.0f};
            } else if (request.mode == Mode::DeformationWeights && group.composite.deformation) {
                group.blur_radius = 0.0f;
                group.composite.surface_source.reset();
                group.composite.material = {};
                group.composite.visual_mask.reset();
                group.composite.blend_mode = stage_node_registry::default_blend_mode;
                group.composite.premultiplied_texture = false;
                group.composite.color = {1.0f, 1.0f, 1.0f, 1.0f};
                if (group.composite.deformation->weighted &&
                    group.composite.deformation->weights.valid()) {
                    group.composite.texture = group.composite.deformation->weights;
                    group.composite.uv = {0.0f, 0.0f, 1.0f, 1.0f};
                    group.composite.color_matrix =
                        weight_channel_color_matrix(request.weight_channel);
                } else {
                    group.composite.texture = {};
                    group.composite.color_matrix.reset();
                }
            } else if (request.mode == Mode::CompositingBypass) {
                group.blur_radius = 0.0f;
                group.composite.visual_mask.reset();
                group.composite.color_matrix.reset();
                group.composite.blend_mode = stage_node_registry::default_blend_mode;
                group.composite.color = {1.0f, 1.0f, 1.0f, 1.0f};
            }
        }

        // World meshes
        if (output.world) {
            if (auto* batch = std::get_if<WorldMeshBatch>(&output.world->pass.content)) {
                for (auto& cmd : batch->commands) {
                    if (cmd.editor_occurrence != target)
                        continue;
                    if (solo_matrix) {
                        cmd.color_matrix =
                            cmd.color_matrix
                                ? compose_color_matrices(*solo_matrix, *cmd.color_matrix)
                                : *solo_matrix;
                    } else if (request.mode == Mode::VisualMask && cmd.visual_mask) {
                        cmd.texture = {};
                        cmd.surface_source.reset();
                        cmd.material_binding.reset();
                        cmd.color_matrix.reset();
                        cmd.blend_mode = stage_node_registry::default_blend_mode;
                        cmd.color = {1.0f, 1.0f, 1.0f, 1.0f};
                        cmd.primitive_mesh = false;
                    } else if (request.mode == Mode::DeformationWeights && cmd.deformation) {
                        cmd.surface_source.reset();
                        cmd.material_binding.reset();
                        cmd.visual_mask.reset();
                        cmd.blend_mode = stage_node_registry::default_blend_mode;
                        cmd.color = {1.0f, 1.0f, 1.0f, 1.0f};
                        cmd.primitive_mesh = false;
                        if (cmd.deformation->weighted && cmd.deformation->weights.valid()) {
                            cmd.texture = cmd.deformation->weights;
                            cmd.uv = {0.0f, 0.0f, 1.0f, 1.0f};
                            cmd.color_matrix = weight_channel_color_matrix(request.weight_channel);
                        } else {
                            cmd.texture = {};
                            cmd.color_matrix.reset();
                        }
                    } else if (request.mode == Mode::CompositingBypass) {
                        cmd.visual_mask.reset();
                        cmd.color_matrix.reset();
                        cmd.blend_mode = stage_node_registry::default_blend_mode;
                        cmd.color.a = 1.0f;
                    }
                }
            }
        }
    }
}

[[nodiscard]] inline std::uint64_t estimate_surface_bytes(RenderSurfaceExtent extent,
                                                          bool depth) noexcept
{
    const std::uint64_t planes = depth ? 2u : 1u;
    return static_cast<std::uint64_t>(extent.width) * extent.height * 4u * planes;
}

[[nodiscard]] inline core::editor::StageViewportInspectionSnapshot
build_stage_viewport_inspection_snapshot(
    const RealizedStageFrame& frame, const core::editor::StageViewportInspectionRequest& request,
    bool standalone_composition)
{
    core::editor::StageViewportInspectionSnapshot snap;
    snap.project_instance_id = request.project_instance_id;
    snap.record_id = request.record_id;
    snap.revision = request.revision;
    snap.request_seq = request.request_seq;
    snap.selection_path = request.selection_path;
    snap.mode = request.mode;
    snap.weight_channel = request.weight_channel;

    std::set<std::uint64_t> seen_surfaces;
    const auto record_surface = [&](const RenderSurfaceLease& lease, const char* kind,
                                    std::string label, std::uint16_t filter_views, bool depth,
                                    bool count_as_effect) {
        if (!lease)
            return;
        const std::uint64_t key =
            (static_cast<std::uint64_t>(lease->surface.slot) << 48) ^ lease->surface.generation;
        if (!seen_surfaces.insert(key).second)
            return;
        const auto bytes = estimate_surface_bytes(lease->extent, depth);
        snap.surfaces.push_back({kind, std::move(label), lease->extent.width, lease->extent.height,
                                 bytes, filter_views, depth});
        ++snap.surface_pool_used;
        ++snap.producer_used;
        snap.view_used = static_cast<std::uint16_t>(snap.view_used + 2u + filter_views);
        if (count_as_effect)
            snap.effect_working_set_bytes += bytes;
    };

    for (const auto& output : frame.outputs) {
        if (output.surface) {
            ++snap.live_output_surfaces;
            const std::string label =
                output.surface_id ? output.surface_id->text() : std::string("stage-output");
            record_surface(output.surface, "output", label, 0, output.world.has_value(), true);
        }
        if (output.world && output.world->pass.target && !output.surface) {
            record_surface(output.world->pass.target, "world", "world-camera", 0, true, false);
        }
        std::map<core::StageOccurrenceId, std::optional<core::StageOccurrenceId>> group_parents;
        for (const auto& group : output.groups)
            group_parents[group.node] = group.parent;
        for (const auto& group : output.groups) {
            ++snap.flattened_groups;
            std::uint16_t depth = 1;
            auto parent = group.parent;
            while (parent && depth < 16) {
                ++depth;
                const auto it = group_parents.find(*parent);
                parent = (it != group_parents.end()) ? it->second : std::nullopt;
            }
            snap.max_flatten_depth = std::max(snap.max_flatten_depth, depth);
            const bool has_blur = group.blur_radius > 0.0f || group.blur_range.maximum > 0.0f;
            std::uint16_t filter_views = 0;
            if (has_blur) {
                ++snap.blurred_groups;
                // Horizontal + vertical separable Gaussian filter views (plus 2 intermediates).
                filter_views = 2;
                if (group.surface) {
                    const auto inter_bytes = estimate_surface_bytes(group.surface->extent, false);
                    snap.effect_working_set_bytes += inter_bytes * 2u;
                }
            }
            record_surface(group.surface, "group", "group#" + std::to_string(group.node.number()),
                           filter_views, false, true);
        }
    }
    for (const auto& [occ, pass] : frame.layout_surfaces) {
        record_surface(pass.target, "layout", "layout#" + std::to_string(occ.number()), 0, false,
                       false);
    }

    const auto address = resolve_inspection_address(request.selection_path, standalone_composition);
    const core::MountedStageNode* node =
        (address && frame.snapshot) ? find_mounted_node(*frame.snapshot, *address) : nullptr;
    if (node) {
        snap.selection_resolved = true;
        const auto target = node->occurrence;
        for (const auto& attachment : node->attachments) {
            if (const auto* comp = std::get_if<core::Compositing>(&attachment)) {
                snap.has_compositing = true;
                if (comp->mask) {
                    snap.has_visual_mask = true;
                    if (const auto* surf_src = comp->mask->surface()) {
                        bool resolved = false;
                        for (const auto& output : frame.outputs) {
                            if (output.stage_surfaces.contains(
                                    {node->key.mount, surf_src->surface}))
                                resolved = true;
                            for (const auto& [k, lease] : output.stage_surfaces)
                                if (k.second == surf_src->surface && lease)
                                    resolved = true;
                        }
                        if (!resolved) {
                            snap.missing_context = true;
                            snap.diagnostics.push_back(
                                "Visual Mask surface '" + surf_src->surface.text() +
                                "' requires Room context (standalone preview).");
                        }
                    }
                }
                if (comp->clip)
                    snap.is_clipped = true;
            } else if (const auto* deform = std::get_if<core::Deformation>(&attachment)) {
                snap.has_deformation = true;
                if (deform->influence)
                    snap.has_deformation_weights = true;
            } else if (const auto* visual = std::get_if<core::Visual>(&attachment)) {
                if (visual->surface) {
                    bool resolved = false;
                    for (const auto& output : frame.outputs) {
                        for (const auto& [k, lease] : output.stage_surfaces)
                            if (k.second == visual->surface->surface && lease)
                                resolved = true;
                    }
                    if (!resolved) {
                        snap.missing_context = true;
                        snap.diagnostics.push_back("Stage Output surface '" +
                                                   visual->surface->surface.text() +
                                                   "' requires Room context (standalone preview).");
                    }
                }
            }
        }
        for (const auto& output : frame.outputs) {
            for (const auto& group : output.groups) {
                if (group.node == target) {
                    snap.has_local_group_bounds = true;
                    if (group.composite.grid) {
                        snap.has_grid = true;
                        snap.grid_cols = (*group.composite.grid)[0];
                        snap.grid_rows = (*group.composite.grid)[1];
                    }
                    if (group.composite.visual_mask)
                        snap.has_visual_mask = true;
                    if (group.composite.deformation) {
                        snap.has_deformation = true;
                        snap.has_deformation_weights = group.composite.deformation->weighted;
                    }
                    if (group.composite.clip)
                        snap.is_clipped = true;
                }
            }
            for (std::size_t i = 0;
                 i < output.geometry.sprites.size() && i < output.batch.commands().size(); ++i) {
                if (output.geometry.sprites[i].node == target) {
                    const auto& cmd = output.batch.commands()[i];
                    if (cmd.grid) {
                        snap.has_grid = true;
                        snap.grid_cols = (*cmd.grid)[0];
                        snap.grid_rows = (*cmd.grid)[1];
                    }
                    if (cmd.clip)
                        snap.is_clipped = true;
                    if (cmd.visual_mask)
                        snap.has_visual_mask = true;
                    if (cmd.deformation) {
                        snap.has_deformation = true;
                        snap.has_deformation_weights = cmd.deformation->weighted;
                    }
                }
            }
            if (output.world) {
                if (const auto* batch = std::get_if<WorldMeshBatch>(&output.world->pass.content)) {
                    for (const auto& cmd : batch->commands) {
                        if (cmd.editor_occurrence != target)
                            continue;
                        if (cmd.grid) {
                            snap.has_grid = true;
                            snap.grid_cols = (*cmd.grid)[0];
                            snap.grid_rows = (*cmd.grid)[1];
                        }
                        if (cmd.visual_mask)
                            snap.has_visual_mask = true;
                        if (cmd.deformation) {
                            snap.has_deformation = true;
                            snap.has_deformation_weights = cmd.deformation->weighted;
                        }
                    }
                }
            }
        }
        using Mode = core::editor::StageViewportInspectionMode;
        if (request.mode == Mode::VisualMask && !snap.has_visual_mask)
            snap.diagnostics.push_back("Selected node has no Visual Mask.");
        if (request.mode == Mode::DeformationWeights && !snap.has_deformation_weights)
            snap.diagnostics.push_back(
                snap.has_deformation
                    ? "Selected deformation uses uniform influence (no weight map)."
                    : "Selected node has no Deformation weight map.");
        if (request.mode == Mode::CompositingBypass && !snap.has_compositing)
            snap.diagnostics.push_back("Selected node has no Compositing attachment.");
    } else if (!request.selection_path.empty()) {
        snap.diagnostics.push_back("Selected occurrence is not present in committed presentation.");
    }
    return snap;
}

inline void
append_inspection_canvas_overlays(QuadBatch& overlay, const RealizedStageFrame& frame,
                                  const core::editor::StageViewportInspectionRequest& request,
                                  bool standalone_composition, float stroke_width = 1.5f)
{
    const auto address = resolve_inspection_address(request.selection_path, standalone_composition);
    const core::MountedStageNode* node =
        (address && frame.snapshot) ? find_mounted_node(*frame.snapshot, *address) : nullptr;

    if (node && (request.show_neutral_grid || request.show_displaced_grid ||
                 request.show_conservative_bounds)) {
        const auto target = node->occurrence;
        const Color neutral_color{0.42f, 0.78f, 0.96f, 0.72f};
        const Color displaced_color{1.0f, 0.62f, 0.16f, 0.92f};
        const Color bounds_color{0.28f, 0.94f, 0.56f, 0.92f};

        for (const auto& output : frame.outputs) {
            if (output.surface || output.world)
                continue;
            const Vec2 origin{output.geometry.viewport.x, output.geometry.viewport.y};
            const auto draw_for_quad = [&](const QuadCommand& cmd, float blur_radius) {
                if (request.show_neutral_grid)
                    append_canvas_grid_wireframe(overlay, cmd, origin, false, stroke_width,
                                                 neutral_color);
                if (request.show_displaced_grid)
                    append_canvas_grid_wireframe(overlay, cmd, origin, true, stroke_width,
                                                 displaced_color);
                if (request.show_conservative_bounds) {
                    const Rect b = compute_canvas_conservative_bounds(cmd, blur_radius);
                    const std::array<Vec2, 4> corners{
                        Vec2{b.x + origin.x, b.y + origin.y},
                        Vec2{b.x + b.width + origin.x, b.y + origin.y},
                        Vec2{b.x + b.width + origin.x, b.y + b.height + origin.y},
                        Vec2{b.x + origin.x, b.y + b.height + origin.y},
                    };
                    append_overlay_quad_outline(overlay, corners, stroke_width * 1.25f,
                                                bounds_color);
                }
            };

            bool matched_group = false;
            for (const auto& group : output.groups) {
                if (group.node == target) {
                    matched_group = true;
                    draw_for_quad(group.composite, group.blur_radius);
                }
            }
            if (!matched_group) {
                for (std::size_t i = 0;
                     i < output.geometry.sprites.size() && i < output.batch.commands().size();
                     ++i) {
                    if (output.geometry.sprites[i].node == target)
                        draw_for_quad(output.batch.commands()[i], 0.0f);
                }
            }
        }
    }

    if (request.show_render_surface_preview && frame.viewport.width > 0 &&
        frame.viewport.height > 0) {
        struct PreviewSurface {
            RenderSurface surface;
            RenderSurfaceExtent extent;
        };
        std::vector<PreviewSurface> preview_surfaces;
        std::set<std::uint64_t> seen;
        const auto add_preview = [&](const RenderSurfaceLease& lease) {
            if (!lease || lease->extent.width == 0 || lease->extent.height == 0)
                return;
            const std::uint64_t key =
                (static_cast<std::uint64_t>(lease->surface.slot) << 48) ^ lease->surface.generation;
            if (!seen.insert(key).second)
                return;
            preview_surfaces.push_back({lease->surface, lease->extent});
        };
        for (const auto& output : frame.outputs) {
            if (output.surface)
                add_preview(output.surface);
            for (const auto& group : output.groups)
                add_preview(group.surface);
            if (output.world && output.world->pass.target && !output.surface)
                add_preview(output.world->pass.target);
        }
        for (const auto& [_, pass] : frame.layout_surfaces)
            add_preview(pass.target);

        constexpr std::size_t k_max_previews = 4;
        const float margin = 12.0f;
        const float gap = 8.0f;
        const float max_tile = std::clamp(frame.viewport.width * 0.16f, 72.0f, 168.0f);
        float cursor_x = margin;
        for (std::size_t i = 0; i < std::min(preview_surfaces.size(), k_max_previews); ++i) {
            const auto& entry = preview_surfaces[i];
            const float aspect =
                static_cast<float>(entry.extent.width) /
                static_cast<float>(std::max<std::uint32_t>(1, entry.extent.height));
            const float tile_w = aspect >= 1.0f ? max_tile : max_tile * aspect;
            const float tile_h = aspect >= 1.0f ? max_tile / aspect : max_tile;
            const float tile_y = frame.viewport.height - margin - tile_h;
            const Rect tile_rect{cursor_x, tile_y, tile_w, tile_h};

            QuadCommand backdrop;
            backdrop.rect = {tile_rect.x - 2.0f, tile_rect.y - 2.0f, tile_rect.width + 4.0f,
                             tile_rect.height + 4.0f};
            backdrop.color = {0.06f, 0.07f, 0.09f, 0.88f};
            overlay.draw(backdrop);

            QuadCommand preview;
            preview.rect = tile_rect;
            preview.uv = {0.0f, 0.0f, 1.0f, 1.0f};
            preview.color = {1.0f, 1.0f, 1.0f, 1.0f};
            preview.surface_source = entry.surface;
            overlay.draw(preview);

            const std::array<Vec2, 4> border{
                Vec2{tile_rect.x, tile_rect.y},
                Vec2{tile_rect.x + tile_rect.width, tile_rect.y},
                Vec2{tile_rect.x + tile_rect.width, tile_rect.y + tile_rect.height},
                Vec2{tile_rect.x, tile_rect.y + tile_rect.height},
            };
            append_overlay_quad_outline(overlay, border, 1.5f, {0.55f, 0.82f, 1.0f, 0.9f});
            cursor_x += tile_w + gap;
        }
    }
}

inline void append_inspection_world_overlays(
    std::vector<EditorWorldOverlayOutput>& world_outputs, const RealizedStageFrame& frame,
    const core::editor::StageViewportInspectionRequest& request, bool standalone_composition)
{
    if (!request.show_neutral_grid && !request.show_displaced_grid &&
        !request.show_conservative_bounds)
        return;
    const auto address = resolve_inspection_address(request.selection_path, standalone_composition);
    const core::MountedStageNode* node =
        (address && frame.snapshot) ? find_mounted_node(*frame.snapshot, *address) : nullptr;
    if (!node)
        return;
    const auto target = node->occurrence;

    const auto transform_point = [](const core::Mat4& m, Vec3 p) -> Vec3 {
        return {
            m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
            m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
            m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14],
        };
    };

    for (const auto& output : frame.outputs) {
        if (!output.world || !output.world->pass.target)
            continue;
        const auto surface = output.world->pass.target->surface;
        auto out_it = std::ranges::find_if(
            world_outputs, [&](const auto& entry) { return entry.output == surface; });
        if (out_it == world_outputs.end()) {
            EditorWorldOverlayOutput entry{};
            entry.output = surface;
            world_outputs.push_back(std::move(entry));
            out_it = std::prev(world_outputs.end());
        }
        const auto* batch = std::get_if<WorldMeshBatch>(&output.world->pass.content);
        if (!batch)
            continue;
        for (const auto& cmd : batch->commands) {
            if (cmd.editor_occurrence != target)
                continue;
            if (const auto* rect = std::get_if<Rect>(&cmd.shape)) {
                const auto push_edge = [&](Vec3 a, Vec3 b, bool read_only) {
                    out_it->bounds.push_back(EditorWorldBoundsEdge{
                        .a = transform_point(cmd.world, a),
                        .b = transform_point(cmd.world, b),
                        .read_only = read_only,
                    });
                };
                if ((request.show_neutral_grid || request.show_displaced_grid) && cmd.grid) {
                    const auto cols = std::max<std::uint16_t>(1, (*cmd.grid)[0]);
                    const auto rows = std::max<std::uint16_t>(1, (*cmd.grid)[1]);
                    for (std::uint16_t ix = 0; ix <= cols; ++ix) {
                        const float x = rect->x + rect->width * (static_cast<float>(ix) / cols);
                        push_edge({x, rect->y, 0.0f}, {x, rect->y + rect->height, 0.0f}, true);
                    }
                    for (std::uint16_t iy = 0; iy <= rows; ++iy) {
                        const float y = rect->y + rect->height * (static_cast<float>(iy) / rows);
                        push_edge({rect->x, y, 0.0f}, {rect->x + rect->width, y, 0.0f}, true);
                    }
                }
                if (request.show_conservative_bounds) {
                    const Vec3 p0{rect->x, rect->y, 0.0f};
                    const Vec3 p1{rect->x + rect->width, rect->y, 0.0f};
                    const Vec3 p2{rect->x + rect->width, rect->y + rect->height, 0.0f};
                    const Vec3 p3{rect->x, rect->y + rect->height, 0.0f};
                    push_edge(p0, p1, false);
                    push_edge(p1, p2, false);
                    push_edge(p2, p3, false);
                    push_edge(p3, p0, false);
                }
            }
        }
    }
}

} // namespace noveltea::editor_inspection

#endif

#endif // NOVELTEA_STAGE_VIEWPORT_INSPECTION_HPP
