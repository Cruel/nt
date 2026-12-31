#pragma once
#ifndef NOVELTEA_CORE_LINE_VOICE_POSITION_HPP
#define NOVELTEA_CORE_LINE_VOICE_POSITION_HPP

#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/flow_handles.hpp"
#include "noveltea/core/session_operation_id.hpp"

#include <optional>
#include <string>

namespace noveltea::core {

// Where the live synchronized Voice of the foreground Line stands in the displayed text.
// Disposable host-frame data: positions are normalized Line reveal progress, and nothing here
// enters SessionState.
struct LineVoicePosition {
    FlowFrameId frame;
    DialogueId dialogue;
    DialogueSegmentId segment;
    std::string text_locale;
    AudioOperationId operation;
    double begin = 0.0;
    double end = 0.0;
    double position = 0.0;
    // Absolute recording times of the playhead and of the last timing marker.
    double time_ms = 0.0;
    double end_ms = 0.0;
    // Start of the next recording waiting for this one to finish.
    std::optional<double> next_begin = std::nullopt;

    bool operator==(const LineVoicePosition&) const = default;
};

// The live Voice of the foreground Line, sampled once per frame.
struct LineVoiceFrame {
    // Replay supplies accepted reveal progress, so ActiveText must not propose its own.
    bool replay = false;
    std::optional<LineVoicePosition> position;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_LINE_VOICE_POSITION_HPP
