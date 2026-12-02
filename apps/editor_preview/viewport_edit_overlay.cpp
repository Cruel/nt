#include "viewport_edit_overlay.hpp"

#include <algorithm>
#include <cmath>

namespace noveltea::editor_preview {

bool ViewportEditOverlay::begin_canvas_move(const core::MountedStage& stage,
                                            const core::CanvasStageOutputFrame& output,
                                            core::StageOccurrenceId occurrence, Vec2 pointer,
                                            std::uint64_t generation)
{
    if (m_drag || stage.space != core::StageSpace::Canvas2D || stage.key != output.stage ||
        !output.viewport.contains(pointer))
        return false;
    const auto node = std::ranges::find_if(
        stage.nodes, [&](const auto& item) { return item.occurrence == occurrence; });
    if (node == stage.nodes.end() ||
        node->authored.record != std::variant<core::StageId, core::CompositionId>{stage.stage} ||
        !node->key.address.composition_instances.empty() || occurrence == output.camera)
        return false;
    const auto camera = std::ranges::find_if(
        stage.nodes, [&](const auto& item) { return item.occurrence == output.camera; });
    const auto evaluated = [&](core::StageOccurrenceId id) {
        return std::ranges::find_if(output.evaluated_nodes,
                                    [&](const auto& item) { return item.occurrence == id; });
    };
    const auto camera_pose = evaluated(output.camera);
    const auto node_pose = evaluated(occurrence);
    if (camera == stage.nodes.end() || camera_pose == output.evaluated_nodes.end() ||
        node_pose == output.evaluated_nodes.end())
        return false;
    const core::Canvas2D* lens = nullptr;
    for (const auto& attachment : camera->attachments)
        if (const auto* feature = std::get_if<core::Camera>(&attachment))
            lens = std::get_if<core::Canvas2D>(&feature->projection);
    if (!lens)
        return false;
    auto view = core::canvas_view_matrix(*lens, camera_pose->transform.world, output.viewport,
                                         node->canvas.zpos, node->canvas.zzoom);
    if (!view)
        return false;
    if (node->parent) {
        const auto parent = evaluated(*node->parent);
        if (parent == output.evaluated_nodes.end())
            return false;
        *view = core::multiply(*view, parent->transform.world);
    }
    const auto inverse = core::inverse_affine(*view);
    if (!inverse)
        return false;
    const auto position = node_pose->transform.local.position;
    m_drag.emplace(
        Drag{{node->authored, occurrence, position}, position, pointer, *inverse, generation});
    return true;
}

bool ViewportEditOverlay::update(Vec2 pointer, std::uint64_t generation)
{
    if (!m_drag || m_drag->generation != generation) {
        cancel();
        return false;
    }
    const auto delta = core::transform_vector(
        m_drag->reference_to_parent, {pointer.x - m_drag->start.x, pointer.y - m_drag->start.y, 0});
    const Vec3 position{m_drag->original.x + delta.x, m_drag->original.y + delta.y,
                        m_drag->original.z};
    if (!std::isfinite(position.x) || !std::isfinite(position.y))
        return false;
    m_drag->move.position = position;
    return true;
}

core::StageTransformSamples ViewportEditOverlay::samples(std::uint64_t generation) const
{
    if (!m_drag || m_drag->generation != generation)
        return {};
    core::TransformOverride transform;
    transform.position = m_drag->move.position;
    return {{m_drag->move.occurrence, transform}};
}

std::optional<ViewportEditOverlay::Move> ViewportEditOverlay::release(std::uint64_t generation)
{
    auto drag = std::exchange(m_drag, std::nullopt);
    if (!drag || drag->generation != generation || drag->move.position == drag->original)
        return std::nullopt;
    return std::move(drag->move);
}

} // namespace noveltea::editor_preview
