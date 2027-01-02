#pragma once
#ifndef NOVELTEA_STAGE_INPUT_HPP
#define NOVELTEA_STAGE_INPUT_HPP

#include "noveltea/stage_presentation.hpp"
#include "noveltea/world_presentation.hpp"

namespace noveltea {

// The old pointer message names are retained at the host boundary only. Capture
// and hit ownership are now the actual Stage occurrence and Input Region.
class StageInputController {
public:
    explicit StageInputController(StagePresentationBackend& stages) : m_stages(stages) {}

    [[nodiscard]] WorldPointerEventResult handle(const WorldPointerEvent& event);
    [[nodiscard]] const core::PresentationHotspot* hovered_target() const;
    struct HoveredCursor {
        std::optional<core::compiled::CursorTarget> cursor;
        std::string owner;
    };
    [[nodiscard]] std::optional<HoveredCursor> hovered_cursor() const;
    [[nodiscard]] std::optional<StageHotspotSelection> highlighted() const;
    [[nodiscard]] bool highlight_pressed() const noexcept
    {
        return m_capture && !m_capture->canceled;
    }
    [[nodiscard]] bool pointer_admitted() const noexcept
    {
        return m_pointer_valid && m_pointer_admitted;
    }
    [[nodiscard]] bool capture_active() const noexcept { return m_capture.has_value(); }
    [[nodiscard]] WorldHotspotDebugObservation debug_observation() const;
    // True when a primary press at `point` would start activating a region in Room Exploration.
    [[nodiscard]] bool exploration_target_at(Vec2 point) const;
    void target_completed();
    void presentation_changed();
    void realization_changed();
    void cancel() noexcept;

private:
    struct Selection {
        core::StageOccurrenceId node;
        core::InputRegionId region;
        std::optional<core::compiled::HotspotRef> ref = std::nullopt;
        std::optional<core::compiled::ResolvedHotspotTarget> authored_target = std::nullopt;
        std::optional<core::MountedCompositionSignal> composition_signal = std::nullopt;
        bool operator==(const Selection&) const = default;
    };
    struct Capture {
        Selection target;
        Vec2 origin;
        std::uint64_t pointer_id;
        bool touch;
        bool primary;
        bool canceled = false;
        std::optional<core::StageOccurrenceId> socket_owner = std::nullopt;
    };
    [[nodiscard]] std::optional<Selection> pick(Vec2 point) const;
    [[nodiscard]] std::optional<core::StageOccurrenceId>
    target_socket_owner(const Selection& selection, bool& present) const;
    [[nodiscard]] const core::PresentationHotspot* semantic(const Selection& selection) const;
    [[nodiscard]] std::optional<Rect> owner_bounds(const Selection& selection) const;
    void refresh_hover();
    void synchronize_generation();

    StagePresentationBackend& m_stages;
    std::optional<Selection> m_hovered;
    std::optional<Capture> m_capture;
    Vec2 m_pointer{};
    bool m_pointer_valid = false;
    bool m_pointer_admitted = false;
    std::uint64_t m_generation = 0;
};

} // namespace noveltea

#endif // NOVELTEA_STAGE_INPUT_HPP
