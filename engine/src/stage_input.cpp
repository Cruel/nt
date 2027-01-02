#include "noveltea/stage_input.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"

#include <algorithm>

namespace noveltea {

const core::PresentationHotspot* StageInputController::semantic(const Selection& selection) const
{
    const auto* frame = m_stages.frame();
    const auto revision = m_stages.revision();
    const auto* snapshot = revision ? m_stages.snapshot(*revision) : nullptr;
    if (!frame || !snapshot || !selection.ref)
        return nullptr;
    const core::SpatialHitResult hit{selection.node, selection.region, {},          {},
                                     std::nullopt,   std::nullopt,     std::nullopt};
    return core::RoomStageProjection::semantic_hotspot(*frame->snapshot, *snapshot, hit);
}

std::optional<StageInputController::Selection> StageInputController::pick(Vec2 point) const
{
    const auto hit = m_stages.pick(point);
    const auto* frame = m_stages.frame();
    const auto revision = m_stages.revision();
    const auto* snapshot = revision ? m_stages.snapshot(*revision) : nullptr;
    if (!hit || !frame)
        return std::nullopt;
    // Composition input is admitted by Stage picking and the runtime validates
    // its mounted owner. Scene-staged Rooms can satisfy Scene waits, but cannot
    // dispatch Room Exploration targets.
    if (auto signal = core::resolve_stage_region_signal(*frame->snapshot, *hit))
        return Selection{hit->node, hit->region, std::nullopt, std::nullopt, std::move(signal)};
    for (const auto& stage : frame->snapshot->stages) {
        const auto node =
            std::ranges::find(stage.nodes, hit->node, &core::MountedStageNode::occurrence);
        if (node == stage.nodes.end())
            continue;
        if (node->transient)
            return std::nullopt; // Controller-local hit, never a gameplay target.
        if (stage.space == core::StageSpace::Canvas2D) {
            const auto* owner = std::get_if<core::CurrentRoomPresentationOwner>(&stage.key.owner);
            if (!snapshot || snapshot->mode != core::PresentationRuntimeMode::Room ||
                (!std::holds_alternative<core::ContinuousStagePresentationOwner>(stage.key.owner) &&
                 (!owner || owner->room != snapshot->current_room)))
                return std::nullopt;
        }
        for (const auto& attachment : node->attachments)
            if (const auto* region = std::get_if<core::InputRegion>(&attachment);
                region && region->id == hit->region && region->target)
                return Selection{hit->node, hit->region, std::nullopt, region->target};
        break;
    }
    if (snapshot)
        if (const auto* hotspot =
                core::RoomStageProjection::semantic_hotspot(*frame->snapshot, *snapshot, *hit))
            return Selection{hit->node, hit->region, hotspot->ref};
    return std::nullopt;
}

bool StageInputController::exploration_target_at(Vec2 point) const
{
    const auto revision = m_stages.revision();
    const auto* snapshot = revision ? m_stages.snapshot(*revision) : nullptr;
    return snapshot && snapshot->mode == core::PresentationRuntimeMode::Room &&
           pick(point).has_value();
}

std::optional<Rect> StageInputController::owner_bounds(const Selection& selection) const
{
    const auto outputs = m_stages.input_outputs();
    for (auto output = outputs.rbegin(); output != outputs.rend(); ++output) {
        if (!output->geometry.admits_input || !output->geometry.viewport.contains(m_pointer))
            continue;
        for (auto sprite = output->geometry.sprites.rbegin();
             sprite != output->geometry.sprites.rend(); ++sprite) {
            if (sprite->node != selection.node)
                continue;
            const auto index =
                static_cast<std::size_t>(sprite.base() - output->geometry.sprites.begin() - 1);
            const auto& commands = output->batch.commands();
            const auto& corners = index < commands.size() && commands[index].affine_corners
                                      ? *commands[index].affine_corners
                                      : sprite->corners;
            const auto [left, right] = std::ranges::minmax_element(corners, {}, &Vec2::x);
            const auto [top, bottom] = std::ranges::minmax_element(corners, {}, &Vec2::y);
            return Rect{left->x, top->y, right->x - left->x, bottom->y - top->y};
        }
        break;
    }
    return std::nullopt;
}

void StageInputController::refresh_hover()
{
    m_hovered = m_pointer_valid && m_pointer_admitted ? pick(m_pointer) : std::nullopt;
}
void StageInputController::synchronize_generation()
{
    if (m_generation == m_stages.generation())
        return;
    m_generation = m_stages.generation();
    m_capture.reset();
    refresh_hover();
}
void StageInputController::presentation_changed() { synchronize_generation(); }
std::optional<core::StageOccurrenceId>
StageInputController::target_socket_owner(const Selection& selection, bool& present) const
{
    present = false;
    const auto* frame = m_stages.frame();
    if (!frame)
        return std::nullopt;
    for (const auto& output : frame->outputs) {
        if (!output.world || !output.world->geometry.admits_input)
            continue;
        for (const auto& region : output.world->geometry.regions)
            if (region.node == selection.node && region.region.id == selection.region) {
                present = true;
                return region.socket_owner;
            }
    }
    return std::nullopt;
}

void StageInputController::realization_changed()
{
    synchronize_generation();
    if (m_capture) {
        bool present = false;
        const auto owner = target_socket_owner(m_capture->target, present);
        if ((m_capture->socket_owner.has_value() && (!present || owner != m_capture->socket_owner)))
            m_capture.reset();
    }
    if (!m_capture)
        refresh_hover();
}
void StageInputController::target_completed()
{
    synchronize_generation();
    refresh_hover();
}
void StageInputController::cancel() noexcept
{
    m_capture.reset();
    m_hovered.reset();
    m_pointer_valid = false;
    m_generation = m_stages.generation();
}
const core::PresentationHotspot* StageInputController::hovered_target() const
{
    return m_hovered ? semantic(*m_hovered) : nullptr;
}
std::optional<StageInputController::HoveredCursor> StageInputController::hovered_cursor() const
{
    if (!m_hovered)
        return std::nullopt;
    if (const auto* hotspot = hovered_target()) {
        auto owner = std::visit(
            [](const auto& ref) {
                using T = std::decay_t<decltype(ref)>;
                if constexpr (std::is_same_v<T, core::compiled::RoomHotspotRef>)
                    return std::string("room-hotspot:") + ref.room.text() + ":" +
                           ref.hotspot_id.text();
                else
                    return std::string("interactable-hotspot:") + ref.interactable.text() + ":" +
                           ref.hotspot_id.text();
            },
            hotspot->ref);
        return HoveredCursor{hotspot->cursor, std::move(owner)};
    }
    const auto* frame = m_stages.frame();
    if (!frame || !m_hovered->authored_target)
        return std::nullopt;
    for (const auto& stage : frame->snapshot->stages)
        for (const auto& node : stage.nodes)
            if (node.occurrence == m_hovered->node)
                for (const auto& attachment : node.attachments)
                    if (const auto* region = std::get_if<core::InputRegion>(&attachment);
                        region && region->id == m_hovered->region && region->admits_input)
                        return HoveredCursor{
                            region->cursor,
                            "stage-region:" + std::to_string(node.occurrence.number()) + ":" +
                                region->id.text()};
    return std::nullopt;
}
std::optional<StageHotspotSelection> StageInputController::highlighted() const
{
    const auto* selected =
        highlight_pressed() ? &m_capture->target : (m_hovered ? &*m_hovered : nullptr);
    if (!selected)
        return std::nullopt;
    const StageHotspotSelection key{selected->node, selected->region};
    const auto* frame = m_stages.frame();
    return selected->ref || (frame && frame->region_highlights.contains(key)) ? std::optional{key}
                                                                              : std::nullopt;
}
WorldHotspotDebugObservation StageInputController::debug_observation() const
{
    WorldHotspotDebugObservation result{.hovered = m_hovered ? m_hovered->ref : std::nullopt,
                                        .pressed = m_capture ? m_capture->target.ref : std::nullopt,
                                        .under_pointer = std::nullopt,
                                        .last_mouse_reference = m_pointer,
                                        .last_mouse_valid = m_pointer_valid,
                                        .capture_active = m_capture.has_value()};
    if (m_pointer_valid)
        if (const auto selected = pick(m_pointer))
            result.under_pointer = selected->ref;
    return result;
}

WorldPointerEventResult StageInputController::handle(const WorldPointerEvent& event)
{
    synchronize_generation();
    WorldPointerEventResult result;
    const auto finish = [&]() {
        result.hovered = m_hovered ? m_hovered->ref : std::nullopt;
        result.pressed = m_capture ? m_capture->target.ref : std::nullopt;
        return result;
    };
    if (event.kind == WorldPointerEventKind::MouseWheel)
        return {};
    if (event.kind == WorldPointerEventKind::Cancel) {
        cancel();
        return finish();
    }
    const bool touch = event.kind == WorldPointerEventKind::TouchDown ||
                       event.kind == WorldPointerEventKind::TouchMove ||
                       event.kind == WorldPointerEventKind::TouchUp;
    m_pointer = event.reference_position;
    m_pointer_valid = !touch;
    m_pointer_admitted = event.admitted;
    if (!event.admitted) {
        m_capture.reset();
        m_hovered.reset();
        return finish();
    }
    const bool moving = event.kind == WorldPointerEventKind::MouseMove ||
                        event.kind == WorldPointerEventKind::TouchMove;
    const bool down = event.kind == WorldPointerEventKind::MouseDown ||
                      event.kind == WorldPointerEventKind::TouchDown;
    if (moving && m_capture && m_capture->pointer_id == event.pointer_id &&
        m_capture->touch == touch) {
        result.consumed = true;
        const auto dx = event.host_position.x - m_capture->origin.x;
        const auto dy = event.host_position.y - m_capture->origin.y;
        if (dx * dx + dy * dy > 64)
            m_capture->canceled = true;
        return finish();
    }
    if (moving) {
        if (!touch) {
            result.hit_test_performed = true;
            refresh_hover();
            result.hit = m_hovered ? m_hovered->ref : std::nullopt;
        }
        return finish();
    }
    if (down) {
        if ((!event.primary && !event.secondary) || m_capture)
            return finish();
        result.hit_test_performed = true;
        const auto selected = pick(event.reference_position);
        if (selected && (event.primary || selected->ref ||
                         (selected->authored_target &&
                          std::holds_alternative<core::compiled::InteractionSubject>(
                              *selected->authored_target)))) {
            bool present = false;
            const auto owner = target_socket_owner(*selected, present);
            result.hit = selected->ref;
            m_capture = Capture{*selected, event.host_position, event.pointer_id,
                                touch,     event.primary,       false,
                                owner};
            m_hovered.reset();
            result.consumed = true;
        }
        return finish();
    }
    if (!m_capture || m_capture->pointer_id != event.pointer_id || m_capture->touch != touch)
        return finish();
    result.consumed = true;
    const auto capture = *m_capture;
    m_capture.reset();
    if (!capture.canceled) {
        result.hit_test_performed = true;
        const auto selected = pick(event.reference_position);
        bool present = false;
        const auto owner = selected ? target_socket_owner(*selected, present) : std::nullopt;
        if (selected && *selected == capture.target && owner == capture.socket_owner) {
            const auto* hotspot = semantic(*selected);
            if (selected->composition_signal && capture.primary)
                result.composition_signal = selected->composition_signal;
            if (hotspot || selected->authored_target || result.composition_signal) {
                result.hit = selected->ref;
                result.target =
                    hotspot ? std::optional{hotspot->target} : selected->authored_target;
                result.primary_activation = capture.primary;
                if (const auto* frame = m_stages.frame()) {
                    const auto viewport = frame->viewport;
                    if (viewport.width > 0 && viewport.height > 0) {
                        core::TriggerContext trigger;
                        trigger.pointer =
                            core::TriggerPoint{event.reference_position.x / viewport.width,
                                               event.reference_position.y / viewport.height};
                        if (const auto bounds = owner_bounds(*selected))
                            trigger.source_bounds = core::TriggerRect{
                                bounds->x / viewport.width, bounds->y / viewport.height,
                                bounds->width / viewport.width, bounds->height / viewport.height};
                        result.trigger_context = trigger;
                    }
                }
            }
        }
    }
    if (!result.target && !result.composition_signal && !touch) {
        refresh_hover();
        if (capture.canceled) {
            result.hit_test_performed = true;
            result.hit = m_hovered ? m_hovered->ref : std::nullopt;
        }
    }
    return finish();
}

} // namespace noveltea
