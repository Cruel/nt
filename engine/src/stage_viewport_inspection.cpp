#include "noveltea/stage_viewport_inspection.hpp"

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT

#include "host/stage_draw_plan.hpp"
#include "render/bgfx/bgfx_stage_surface_executor.hpp"
#include "render/bgfx/render_host.hpp"
#include "render/bgfx/stage_producer_schedule.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/stage_presentation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace noveltea::editor_inspection {
namespace {

[[nodiscard]] std::optional<core::StageNodeAddress>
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

[[nodiscard]] const core::MountedStageNode* find_mounted_node(const core::StageSnapshot& snapshot,
                                                              const core::StageNodeAddress& address)
{
    for (const auto& stage : snapshot.stages) {
        for (const auto& node : stage.nodes) {
            if (node.key.address == address)
                return &node;
        }
    }
    return nullptr;
}

[[nodiscard]] std::set<core::StageOccurrenceId>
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

[[nodiscard]] std::optional<core::ColorMatrix>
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

[[nodiscard]] std::optional<core::ColorMatrix>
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
[[nodiscard]] core::ColorMatrix compose_color_matrices(const core::ColorMatrix& outer,
                                                       const core::ColorMatrix& inner) noexcept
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

[[nodiscard]] std::array<Vec2, 4> quad_corners(const QuadCommand& command) noexcept
{
    if (command.affine_corners)
        return *command.affine_corners;
    const auto& r = command.rect;
    return {Vec2{r.x, r.y}, Vec2{r.x + r.width, r.y}, Vec2{r.x + r.width, r.y + r.height},
            Vec2{r.x, r.y + r.height}};
}

void append_overlay_segment(QuadBatch& batch, Vec2 a, Vec2 b, float thickness, Color color)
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

void append_overlay_quad_outline(QuadBatch& batch, const std::array<Vec2, 4>& corners,
                                 float thickness, Color color)
{
    for (std::size_t i = 0; i < 4; ++i)
        append_overlay_segment(batch, corners[i], corners[(i + 1) % 4], thickness, color);
}

void append_canvas_grid_wireframe(QuadBatch& batch, const QuadCommand& command, Vec2 origin,
                                  bool displaced, Color color)
{
    if (!command.grid)
        return;
    QuadCommand wire;
    wire.grid = command.grid;
    wire.editor_wireframe = true;
    wire.color = color;
    wire.affine_corners = quad_corners(command);
    for (auto& point : *wire.affine_corners) {
        point.x += origin.x;
        point.y += origin.y;
    }
    if (displaced)
        wire.deformation = command.deformation;
    batch.draw(std::move(wire));
}

[[nodiscard]] Rect compute_canvas_conservative_bounds(const QuadCommand& command) noexcept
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
    float pad_x = 0.0f;
    float pad_y = 0.0f;
    if (command.deformation) {
        auto reach = command.deformation->reach;
        reach.x /= command.deformation->artwork.width;
        reach.y /= command.deformation->artwork.height;
        pad_x += std::abs(reach.x * (corners[1].x - corners[0].x)) +
                 std::abs(reach.y * (corners[3].x - corners[0].x));
        pad_y += std::abs(reach.x * (corners[1].y - corners[0].y)) +
                 std::abs(reach.y * (corners[3].y - corners[0].y));
    }
    return {min_x - pad_x, min_y - pad_y, (max_x - min_x) + pad_x * 2.0f,
            (max_y - min_y) + pad_y * 2.0f};
}

} // namespace

// Editor-local transform of a copied output list for focused preview inspection.
// Never mutates the committed RealizedStageFrame, gameplay picking, or authored data.
void apply_focused_stage_inspection(std::vector<RealizedStageOutput>& outputs,
                                    const core::StageSnapshot& snapshot,
                                    const core::editor::StageViewportInspectionRequest& request,
                                    bool standalone_composition)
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
                        cmd.emission.reset();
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
                        cmd.emission.reset();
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
                        cmd.emission.reset();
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
                group.composite.emission.reset();
                group.blur_radius = 0.0f;
                group.composite.surface_source.reset();
                group.composite.texture = {};
                group.composite.material = {};
                group.composite.color_matrix.reset();
                group.composite.blend_mode = stage_node_registry::default_blend_mode;
                group.composite.premultiplied_texture = false;
                group.composite.color = {1.0f, 1.0f, 1.0f, 1.0f};
            } else if (request.mode == Mode::DeformationWeights && group.composite.deformation) {
                group.composite.emission.reset();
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
                group.composite.emission.reset();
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
                        cmd.emission.reset();
                        cmd.texture = {};
                        cmd.surface_source.reset();
                        cmd.material_binding.reset();
                        cmd.color_matrix.reset();
                        cmd.blend_mode = stage_node_registry::default_blend_mode;
                        cmd.color = {1.0f, 1.0f, 1.0f, 1.0f};
                        cmd.primitive_mesh = false;
                    } else if (request.mode == Mode::DeformationWeights && cmd.deformation) {
                        cmd.emission.reset();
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
                        cmd.emission.reset();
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

const RealizedStageOutput* find_inspected_output(const RealizedStageFrame& frame,
                                                 std::uint32_t authored_index) noexcept
{
    if (!frame.snapshot || frame.snapshot->stages.empty())
        return nullptr;
    const auto& stage = frame.snapshot->stages.front().key;
    const auto found = std::ranges::find_if(frame.outputs, [&](const auto& output) {
        return output.authored_index == authored_index && output.geometry.stage == stage;
    });
    return found == frame.outputs.end() ? nullptr : &*found;
}

std::optional<StageSurfacePass> stage_output_pass(const RealizedStageOutput& output)
{
    if (output.world)
        return output.world->pass;
    const auto& target = output.surface ? output.surface : output.filtered_canvas_viewport;
    if (!target)
        return std::nullopt;
    auto passes = compose_canvas_groups(output).passes;
    const auto found = std::ranges::find(passes, target, &StageSurfacePass::target);
    return found == passes.end() ? std::nullopt : std::optional{std::move(*found)};
}

core::editor::StageOutputInspectionReport describe_stage_output(
    const RealizedStageFrame& frame, const core::editor::StageOutputInspectionTarget& target,
    const std::function<StageOutputCost(const StageSurfacePass&)>& cost, Vec2 direct_scale)
{
    using Mode = core::editor::StageOutputInspectionMode;
    using Block = core::editor::StageOutputInspectionBlock;
    core::editor::StageOutputInspectionReport report;
    report.index = target.index;
    report.mode = target.mode;
    const auto block = [&](Mode mode) -> Block& {
        return report.blocks[static_cast<std::size_t>(mode)];
    };
    const auto* output = find_inspected_output(frame, target.index);
    if (!output) {
        report.blocks.fill(Block::MissingOutput);
        block(Mode::Final) = Block::None;
        return report;
    }
    report.resolved = true;
    const auto pass = stage_output_pass(*output);
    if (pass) {
        const auto measured = cost(*pass);
        report.width = pass->target->extent.width;
        report.height = pass->target->extent.height;
        report.requested_pipeline = measured.pipeline.requested;
        report.effective_pipeline = measured.pipeline.effective;
        report.fallback_reason = measured.pipeline.fallback_reason;
        report.passes = measured.passes;
        report.bytes = measured.bytes;
    } else {
        const auto& viewport = output->geometry.viewport;
        report.width = static_cast<std::uint32_t>(std::ceil(viewport.width * direct_scale.x));
        report.height = static_cast<std::uint32_t>(std::ceil(viewport.height * direct_scale.y));
    }
    const bool hdr = report.effective_pipeline == "hdr";
    if (hdr)
        report.format = "rgba16f";
    if (!pass || !pass->effect || pass->effect->postprocess.empty())
        block(Mode::NoPostprocess) = Block::NoPostprocess;
    const auto linear = hdr                                  ? Block::None
                        : report.requested_pipeline == "hdr" ? Block::HdrFallback
                                                             : Block::SdrOutput;
    block(Mode::HdrIntensity) = linear;
    const auto bloom = linear != Block::None || (pass->effect && pass->effect->bloom)
                           ? linear
                           : Block::BloomDisabled;
    block(Mode::BloomThreshold) = block(Mode::Bloom) = bloom;
    return report;
}

void set_inspected_image(StageSurfacePass& pass,
                         const core::editor::StageOutputInspectionTarget& target)
{
    using Mode = core::editor::StageOutputInspectionMode;
    if (!pass.effect || target.mode == Mode::Final)
        return;
    auto& effect = *pass.effect;
    // Every other mode shows the output before its Stage Output passes.
    effect.postprocess.clear();
    effect.reserve_postprocess(pass.target->extent);
    switch (target.mode) {
    case Mode::BloomThreshold:
        effect.inspection = StageOutputInspection::BloomThreshold;
        break;
    case Mode::Bloom:
        effect.inspection = StageOutputInspection::Bloom;
        break;
    case Mode::HdrIntensity:
        effect.bloom.reset();
        effect.inspection = StageOutputInspection::HdrIntensity;
        break;
    case Mode::Final:
    case Mode::NoPostprocess:
        break;
    }
}

void isolate_inspected_output(StageDrawPlan& plan, const RealizedStageFrame& frame,
                              const RealizedStageOutput& output, const RenderSurfaceLease& image)
{
    const auto index = static_cast<std::size_t>(&output - frame.outputs.data());
    const auto shown = std::ranges::find_if(plan.outputs, [&](const auto& entry) {
        return !output.surface && entry.frame_output_index == index;
    });
    StageDrawOutput isolated{output.geometry.viewport, {}, {}};
    if (shown != plan.outputs.end())
        isolated.editor_world_surface = shown->editor_world_surface;
    isolated.frame_output_index = index;
    Rect area = isolated.viewport;
    if (output.surface) {
        // A camera feed has no place of its own on screen.
        isolated.viewport = {0, 0, frame.viewport.width, frame.viewport.height};
        const float width = image->extent.width, height = image->extent.height;
        const float fit = std::min(frame.viewport.width / width, frame.viewport.height / height);
        area = {(frame.viewport.width - width * fit) / 2,
                (frame.viewport.height - height * fit) / 2, width * fit, height * fit};
    }
    isolated.world.draw_colored_quad(isolated.viewport, {0, 0, 0, 1});
    QuadCommand quad;
    quad.rect = area;
    quad.surface_source = image->surface;
    quad.premultiplied_texture = true;
    quad.color = {1, 1, 1, 1};
    isolated.world.draw(quad);
    plan.outputs.clear();
    plan.outputs.push_back(std::move(isolated));
    plan.overlays.clear();
}

static void append_audio_readouts(
    std::vector<std::string>& readouts, const RealizedStageFrame& frame,
    const core::MountedStageNode& node, const core::StageAcousticFrame* audition,
    const std::function<std::string_view(const core::MountedStageNode&, bool)>& audio_state)
{
    const auto* source = core::stage_audio_source(node.attachments);
    const auto video = core::audible_stage_video(node.attachments);
    if (!source && !video)
        return;
    std::optional<core::StageAcousticFrame> viewport;
    if (!audition) {
        viewport = stage_acoustic_frame(frame, frame.outputs, {});
        audition = &*viewport;
    }
    const auto target = core::resolve_stage_acoustic_occurrence(*audition, node.occurrence);
    const auto* mount = target ? core::find_acoustic_mount(*audition, *target) : nullptr;
    if (!target || !mount)
        return;
    const auto append = [&](std::string_view name, std::optional<core::AcousticMode> mode,
                            core::AcousticAttenuation attenuation, core::AcousticCone cone,
                            float volume, bool soundtrack) {
        auto result = core::evaluate_acoustics({.pose = target->pose,
                                                .mode = mode.value_or(core::AcousticMode::Pan),
                                                .attenuation = attenuation,
                                                .cone = cone,
                                                .canvas = target->canvas},
                                               mount->listener);
        if (!result)
            return;
        if (!mode) {
            result->gains = mount->listener ? core::StereoGains{1, 1} : core::StereoGains{0, 0};
            result->pan = 0;
        }
        std::ostringstream text;
        text << std::fixed << std::setprecision(3) << name << " · "
             << (!mode                                                   ? "Stereo"
                 : result->effective_mode == core::AcousticMode::Spatial ? "Spatial"
                                                                         : "Pan");
        if (audio_state)
            text << " · " << audio_state(node, soundtrack);
        if (result->distance)
            text << " · Distance " << *result->distance << " m";
        if (mode)
            text << " · Pan " << result->pan;
        if (mode && result->effective_mode == core::AcousticMode::Spatial)
            text << " · Cone gain " << result->cone_gain;
        text << " · Pre-ramp, pre-filter targets L " << result->gains.left * volume << " / R "
             << result->gains.right * volume;
        readouts.push_back(text.str());
    };
    if (source) {
        const auto level = mount->levels.find(node.occurrence);
        append("Audio Source", source->mode,
               source->attenuation.value_or(core::AcousticAttenuation{}),
               source->cone.value_or(core::AcousticCone{}),
               level == mount->levels.end() ? source->gain : level->second.final.gain, false);
    }
    if (video)
        append("Soundtrack", video->audio->mode,
               video->audio->attenuation.value_or(core::AcousticAttenuation{}),
               video->audio->cone.value_or(core::AcousticCone{}), video->audio->volume, true);
    if (!mount->listener)
        readouts.push_back(
            mount->listener_unavailable
                ? "The selected Audio Listener has no usable pose. This mount is silent."
                : "This mount is silent without a listening viewport Camera or an explicit Audio "
                  "Listener.");
    if (target->canvas && ((source && source->mode == core::AcousticMode::Spatial) ||
                           (video && video->audio->mode == core::AcousticMode::Spatial)))
        readouts.push_back(
            "Canvas uses projected pan. World distance and cone settings are inactive.");
}

[[nodiscard]] core::editor::StageViewportInspectionSnapshot
build_stage_viewport_inspection_snapshot(
    const RealizedStageFrame& frame, const core::editor::StageViewportInspectionRequest& request,
    bool standalone_composition, const HdrCapabilityDiagnostics& capability,
    const core::StageAcousticFrame* audition,
    const std::function<std::string_view(const core::MountedStageNode&, bool)>& audio_state)
{
    core::editor::StageViewportInspectionSnapshot snap;
    snap.project_instance_id = request.project_instance_id;
    snap.record_id = request.record_id;
    snap.revision = request.revision;
    snap.request_seq = request.request_seq;
    snap.selection_path = request.selection_path;
    snap.mode = request.mode;
    snap.weight_channel = request.weight_channel;

    using namespace bgfx_backend;
    snap.surface_pool_capacity = RenderSurfacePool::capacity;
    snap.producer_capacity = stage_producer_capacity;
    snap.view_capacity = stage_view_capacity;
    snap.effect_working_set_capacity_bytes = EffectWorkingSet::capacity;
    std::vector<RenderSurface> seen;
    const auto record_pass = [&](const StageSurfacePass& pass, const char* kind,
                                 std::string label) {
        const auto& lease = pass.target;
        if (!lease || std::ranges::find(seen, lease->surface) != seen.end())
            return;
        seen.push_back(lease->surface);
        const bool world = std::holds_alternative<WorldMeshBatch>(pass.content);
        const auto bytes = EffectSurfaceAllocation{.kind = EffectSurfaceAllocation::Kind::Output,
                                                   .extent = lease->extent,
                                                   .format = lease->format,
                                                   .depth = world}
                               .bytes();
        const auto cost = StageSurfaceExecutor::stage_output_cost(pass, capability, world);
        const auto filters = static_cast<std::uint16_t>(cost.passes - 2);
        snap.surfaces.push_back({kind, std::move(label), lease->extent.width, lease->extent.height,
                                 bytes, filters, world});
        ++snap.surface_pool_used;
        if (std::holds_alternative<LayoutSurfaceBatch>(pass.content)) {
            const auto scratch =
                EffectSurfaceAllocation{.kind = EffectSurfaceAllocation::Kind::LayoutScratch,
                                        .extent = lease->extent,
                                        .format = RenderSurfaceFormat::Rgba8,
                                        .depth = false}
                    .bytes();
            snap.effect_working_set_bytes += bytes + scratch;
            return;
        }
        if (std::holds_alternative<LayoutSurfaceMaterialBatch>(pass.content)) {
            const auto scratch =
                EffectSurfaceAllocation{.kind = EffectSurfaceAllocation::Kind::Scratch,
                                        .extent = lease->extent,
                                        .format = lease->format,
                                        .depth = false}
                    .bytes();
            ++snap.producer_used;
            snap.view_used = static_cast<std::uint16_t>(snap.view_used + 2);
            snap.effect_working_set_bytes += bytes + scratch;
            return;
        }
        ++snap.producer_used;
        snap.view_used = static_cast<std::uint16_t>(snap.view_used + cost.passes);
        if (pass.effect)
            snap.effect_working_set_bytes += cost.bytes;
    };

    for (const auto& output : frame.outputs) {
        if (output.surface)
            ++snap.live_output_surfaces;
        const auto label =
            output.surface_id ? output.surface_id->text() : std::string("stage-output");
        if (output.world) {
            record_pass(output.world->pass, output.surface ? "output" : "world",
                        output.surface ? label : "world-camera");
            continue;
        }
        std::map<core::StageOccurrenceId, std::optional<core::StageOccurrenceId>> group_parents;
        for (const auto& group : output.groups) {
            group_parents[group.node] = group.parent;
            ++snap.flattened_groups;
            if (group.blur_range.maximum > 0)
                ++snap.blurred_groups;
            std::uint16_t depth = 1;
            auto parent = group.parent;
            while (parent && depth < maximum_flatten_depth) {
                ++depth;
                const auto it = group_parents.find(*parent);
                parent = it == group_parents.end() ? std::nullopt : it->second;
            }
            snap.max_flatten_depth = std::max(snap.max_flatten_depth, depth);
        }
        for (const auto& pass : compose_canvas_groups(output).passes) {
            const auto group =
                std::ranges::find(output.groups, pass.target, &RealizedStageOutput::Group::surface);
            if (group != output.groups.end())
                record_pass(pass, "group", "group#" + std::to_string(group->node.number()));
            else
                record_pass(pass, "output", label);
        }
    }
    for (const auto& [occ, pass] : frame.layout_surfaces)
        record_pass(pass, "layout", "layout#" + std::to_string(occ.number()));
    for (const auto& [occ, pass] : frame.layout_surface_materials)
        record_pass(pass, "layout", "layout#" + std::to_string(occ.number()));

    const auto address = resolve_inspection_address(request.selection_path, standalone_composition);
    const core::MountedStageNode* node =
        (address && frame.snapshot) ? find_mounted_node(*frame.snapshot, *address) : nullptr;
    if (node) {
        append_audio_readouts(snap.audio_readouts, frame, *node, audition, audio_state);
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

void append_inspection_canvas_overlays(QuadBatch& overlay, const RealizedStageFrame& frame,
                                       const core::editor::StageViewportInspectionRequest& request,
                                       bool standalone_composition, float stroke_width)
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
            const auto draw_for_quad = [&](const QuadCommand& cmd) {
                if (request.show_neutral_grid)
                    append_canvas_grid_wireframe(overlay, cmd, origin, false, neutral_color);
                if (request.show_displaced_grid)
                    append_canvas_grid_wireframe(overlay, cmd, origin, true, displaced_color);
                if (request.show_conservative_bounds) {
                    const Rect b = compute_canvas_conservative_bounds(cmd);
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
                    if (!group.surface)
                        continue;
                    const auto composition = compose_canvas_groups(output);
                    const auto inspect = [&](const QuadBatch& batch) {
                        for (const auto& command : batch.commands()) {
                            if (command.surface_source != group.surface->surface)
                                continue;
                            auto placed = command;
                            if (group.parent) {
                                const auto parent = output.geometry.groups.find(*group.parent);
                                if (parent != output.geometry.groups.end() &&
                                    (parent->second.bounds || parent->second.shared_bounds)) {
                                    placed.affine_corners = quad_corners(command);
                                    for (auto& corner : *placed.affine_corners) {
                                        const auto p = core::transform_point(
                                            parent->second.frame, {corner.x, corner.y, 0});
                                        corner = {p.x, p.y};
                                    }
                                }
                            }
                            draw_for_quad(placed);
                        }
                    };
                    inspect(composition.batch);
                    for (const auto& pass : composition.passes)
                        if (const auto* batch = std::get_if<QuadBatch>(&pass.content))
                            inspect(*batch);
                }
            }
            if (!matched_group) {
                for (std::size_t i = 0;
                     i < output.geometry.sprites.size() && i < output.batch.commands().size();
                     ++i) {
                    if (output.geometry.sprites[i].node == target)
                        draw_for_quad(output.batch.commands()[i]);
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

void append_inspection_world_overlays(std::vector<EditorWorldOverlayOutput>& world_outputs,
                                      const RealizedStageFrame& frame,
                                      const core::editor::StageViewportInspectionRequest& request,
                                      bool standalone_composition)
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
                const auto wire = [&](bool displaced) {
                    WorldMeshCommand grid{.shape = *rect,
                                          .world = cmd.world,
                                          .color =
                                              displaced ? Color{1, 0, 0, 0} : Color{0, 0, 1, 0},
                                          .surface_source = std::nullopt,
                                          .grid = cmd.grid};
                    if (displaced)
                        grid.deformation = cmd.deformation;
                    out_it->inspection_grids.push_back(std::move(grid));
                };
                if (cmd.grid && request.show_neutral_grid)
                    wire(false);
                if (cmd.grid && request.show_displaced_grid)
                    wire(true);
                if (request.show_conservative_bounds) {
                    const auto reach = cmd.deformation ? cmd.deformation->reach : Vec2{};
                    const float z = cmd.deformation ? cmd.deformation->depth_reach : 0;
                    const float left = rect->x - rect->width * reach.x;
                    const float right = rect->x + rect->width * (1 + reach.x);
                    const float top = rect->y - rect->height * reach.y;
                    const float bottom = rect->y + rect->height * (1 + reach.y);
                    const std::array<Vec2, 4> corners{
                        {{left, top}, {right, top}, {right, bottom}, {left, bottom}}};
                    for (std::size_t i = 0; i < corners.size(); ++i) {
                        const auto a = corners[i], b = corners[(i + 1) % corners.size()];
                        push_edge({a.x, a.y, -z}, {b.x, b.y, -z}, false);
                        if (z > 0) {
                            push_edge({a.x, a.y, z}, {b.x, b.y, z}, false);
                            push_edge({a.x, a.y, -z}, {a.x, a.y, z}, false);
                        }
                    }
                }
            }
        }
    }
}

} // namespace noveltea::editor_inspection

#endif
