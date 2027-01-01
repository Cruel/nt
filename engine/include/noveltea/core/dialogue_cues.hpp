#pragma once
#ifndef NOVELTEA_CORE_DIALOGUE_CUES_HPP
#define NOVELTEA_CORE_DIALOGUE_CUES_HPP

#include "noveltea/core/displayed_text.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/line_voice_position.hpp"
#include "noveltea/core/prepared_speech.hpp"

#include <optional>
#include <span>
#include <string_view>

namespace noveltea::core {

class SessionState;
struct PresentedTextState;

enum class DialogueSpeechRevealMode {
    Ordinary,
    Instant,
    ClickAhead
};

struct DialogueSpeechVoice {
    std::uint64_t start = 0;
    std::uint64_t end = 0;
    std::uint32_t display_length = 0;
    std::span<const RevealTimingMarker> markers;
};

struct PlacedDialogueExpression {
    const compiled::DialogueSpeakerExpressionCue* cue;
    DialogueCuePlacementInput placement;
};

struct DialogueSpeechSample {
    std::size_t revealed_graphemes = 0;
    const compiled::DialogueSpeakerExpressionCue* baseline = nullptr;
    const compiled::DialogueSpeakerExpressionCue* span = nullptr;

    [[nodiscard]] const compiled::DialogueSpeakerExpressionCue* expression() const noexcept
    {
        return span ? span : baseline;
    }
};

[[nodiscard]] DialogueSpeechSample
evaluate_dialogue_speech(const DisplayedTextMap& map, const DialogueSpeechVoice& voice,
                         std::span<const PlacedDialogueExpression> expressions, double time_ms,
                         DialogueSpeechRevealMode mode);

[[nodiscard]] DialogueCueId dialogue_cue_id(const compiled::DialogueSemanticCue& cue);

[[nodiscard]] const compiled::DialogueLineSegment*
find_dialogue_line(const CompiledProject& project, const DialogueFrame& frame);

// The Message whose translations place the cues of `line`.
[[nodiscard]] std::optional<MessageId>
dialogue_cue_message(const compiled::DialogueLineSegment& line,
                     const std::optional<PresentedTextState>& text);

[[nodiscard]] DialogueCuePlacementInput
resolved_dialogue_cue_placement(const compiled::DialogueSemanticCue& cue,
                                const CompiledProject& project, std::string_view locale,
                                const std::optional<MessageId>& message_id);

[[nodiscard]] DisplayedTextMap displayed_text_map(const CompiledProject& project,
                                                  std::string_view locale,
                                                  const std::optional<PresentedTextState>& text);

// Empty unless the foreground Line has `voice_cue` and `speech` has a track matching its text.
[[nodiscard]] std::optional<LineVoicePosition>
sample_line_voice(const CompiledProject& project, const SessionState& state,
                  std::string_view locale, const DialogueCueId& voice_cue,
                  const std::optional<DialogueCueId>& next_voice_cue, AudioOperationId operation,
                  const PreparedSpeech& speech, double time_ms);

// The Expression span to show on the foreground Line. Spans inside the range of a live matching
// Voice follow its position, all others the logical reveal position. It is derived on every
// projection, so nothing about an active span is stored or restored.
[[nodiscard]] const compiled::DialogueSpeakerExpressionCue*
active_expression_span(const CompiledProject& project, const SessionState& state,
                       std::string_view locale, const LineVoicePosition* voice = nullptr);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_DIALOGUE_CUES_HPP
