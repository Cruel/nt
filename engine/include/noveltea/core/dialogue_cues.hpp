#pragma once
#ifndef NOVELTEA_CORE_DIALOGUE_CUES_HPP
#define NOVELTEA_CORE_DIALOGUE_CUES_HPP

#include "noveltea/core/displayed_text.hpp"
#include "noveltea/core/flow.hpp"

#include <optional>
#include <string_view>

namespace noveltea::core {

class SessionState;
struct PresentedTextState;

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

// The Expression span under the logical reveal position of the foreground Line. It is derived on
// every projection, so nothing about an active span is stored or restored.
[[nodiscard]] const compiled::DialogueSpeakerExpressionCue*
active_expression_span(const CompiledProject& project, const SessionState& state,
                       std::string_view locale);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_DIALOGUE_CUES_HPP
