#include <noveltea/core/dialogue_cues.hpp>
#include <noveltea/core/prepared_speech.hpp>
#include <noveltea/core/session_state.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace noveltea::core {

DialogueCueId dialogue_cue_id(const compiled::DialogueSemanticCue& cue)
{
    return std::visit([](const auto& value) { return value.id; }, cue);
}

const compiled::DialogueLineSegment* find_dialogue_line(const CompiledProject& project,
                                                        const DialogueFrame& frame)
{
    if (!frame.position.segment)
        return nullptr;
    const auto* dialogue = project.find_dialogue(frame.dialogue);
    if (!dialogue)
        return nullptr;
    for (const auto& candidate : dialogue->program.blocks) {
        const auto* sequence = std::get_if<compiled::DialogueSequenceBlock>(&candidate);
        if (!sequence || sequence->id != frame.position.block)
            continue;
        for (const auto& segment : sequence->segments) {
            const auto* line = std::get_if<compiled::DialogueLineSegment>(&segment);
            if (line && line->id == *frame.position.segment)
                return line;
        }
    }
    return nullptr;
}

std::optional<MessageId> dialogue_cue_message(const compiled::DialogueLineSegment& line,
                                              const std::optional<PresentedTextState>& text)
{
    if (text && text->localized_message)
        return text->localized_message->message_id;
    if (const auto* message = std::get_if<MessageRef>(&line.text.source))
        return message->id;
    return std::nullopt;
}

DialogueCuePlacementInput
resolved_dialogue_cue_placement(const compiled::DialogueSemanticCue& cue,
                                const CompiledProject& project, std::string_view locale,
                                const std::optional<MessageId>& message_id)
{
    auto result = dialogue_cue_placement(cue);
    if (message_id) {
        const MessageRealizer realizer(project.localization());
        if (const auto* entry = realizer.resolved_entry(*message_id, locale)) {
            const auto placement = std::ranges::find(entry->dialogue_cues, dialogue_cue_id(cue),
                                                     &compiled::LocalizedDialogueCuePlacement::id);
            if (placement != entry->dialogue_cues.end()) {
                result.start = placement->position.start;
                result.end = placement->position.end;
                result.order = placement->position.order;
            }
        }
    }
    return result;
}

DisplayedTextMap displayed_text_map(const CompiledProject& project, std::string_view locale,
                                    const std::optional<PresentedTextState>& text)
{
    if (!text)
        return DisplayedTextMap::identity({}, TextMarkup::Plain);
    if (text->localized_message) {
        const MessageRealizer realizer(project.localization());
        if (auto map = DisplayedTextMap::message(
                realizer, {text->localized_message->message_id, locale,
                           text->localized_message->arguments, text->markup}))
            return std::move(*map);
    }
    return DisplayedTextMap::identity(text->text, text->markup);
}

namespace {

const DialogueFrame* foreground_line_frame(const SessionState& state)
{
    const auto* frame = state.flow_stack().empty()
                            ? nullptr
                            : std::get_if<DialogueFrame>(&state.flow_stack().back());
    return frame && frame->position.stage == DialogueFramePosition::Stage::ApplySegmentEffects
               ? frame
               : nullptr;
}

} // namespace

std::optional<LineVoicePosition>
sample_line_voice(const CompiledProject& project, const SessionState& state,
                  std::string_view locale, const DialogueCueId& voice_cue,
                  const std::optional<DialogueCueId>& next_voice_cue, AudioOperationId operation,
                  const PreparedSpeech& speech, double time_ms)
{
    const auto* frame = foreground_line_frame(state);
    const auto* line = frame ? find_dialogue_line(project, *frame) : nullptr;
    if (!line || !std::isfinite(time_ms))
        return std::nullopt;
    const auto* track =
        speech.find_reveal_track({std::string(frame->dialogue.text()), std::string(line->id.text()),
                                  std::string(voice_cue.text()), std::string(locale)});
    if (!track)
        return std::nullopt;

    const auto text = state.presented_text();
    const auto message = dialogue_cue_message(*line, text);
    const compiled::DialogueSemanticCue* cue = nullptr;
    const compiled::DialogueSemanticCue* next = nullptr;
    std::size_t synchronized_voices = 0;
    for (const auto& candidate : line->cues) {
        const auto* voice = std::get_if<compiled::DialogueVoiceCue>(&candidate);
        if (!voice || !voice->speech_sync)
            continue;
        ++synchronized_voices;
        if (voice->id == voice_cue)
            cue = &candidate;
        else if (next_voice_cue && voice->id == *next_voice_cue)
            next = &candidate;
    }
    if (!cue)
        return std::nullopt;
    const auto placement = resolved_dialogue_cue_placement(*cue, project, locale, message);
    // Only a lone Voice covers its Line without an explicit span.
    if (!placement.end && synchronized_voices != 1)
        return std::nullopt;
    const auto map = displayed_text_map(project, locale, text);
    const auto end = placement.end.value_or(map.authored_length());
    if (end <= placement.start || end > map.authored_length() ||
        end - placement.start != track->display_length)
        return std::nullopt;

    const double grapheme = reveal_timing_position(track->markers, time_ms);
    const auto whole = static_cast<std::uint64_t>(grapheme);
    const double low = map.progress(placement.start + whole);
    const double high = map.progress(std::min(placement.start + whole + 1, end));
    LineVoicePosition result{.frame = frame->frame_id,
                             .dialogue = frame->dialogue,
                             .segment = line->id,
                             .text_locale = std::string(locale),
                             .operation = operation,
                             .begin = map.progress(placement.start),
                             .end = map.progress(end),
                             .position = low + (high - low) * (grapheme - std::floor(grapheme)),
                             .time_ms = time_ms,
                             .end_ms = static_cast<double>(track->markers.back().time_ms)};
    if (next)
        result.next_begin =
            map.progress(resolved_dialogue_cue_placement(*next, project, locale, message).start);
    return result;
}

const compiled::DialogueSpeakerExpressionCue* active_expression_span(const CompiledProject& project,
                                                                     const SessionState& state,
                                                                     std::string_view locale,
                                                                     const LineVoicePosition* voice)
{
    const auto* frame = foreground_line_frame(state);
    const auto* line = frame ? find_dialogue_line(project, *frame) : nullptr;
    if (!line)
        return nullptr;
    if (voice && (voice->frame != frame->frame_id || voice->dialogue != frame->dialogue ||
                  voice->segment != line->id || voice->text_locale != locale))
        voice = nullptr;
    const auto text = state.presented_text();
    const auto message = dialogue_cue_message(*line, text);
    const auto reveal = frame->position.reveal_progress;
    std::optional<DisplayedTextMap> map;
    const compiled::DialogueSpeakerExpressionCue* revealed = nullptr;
    for (const auto& cue : line->cues) {
        const auto* expression = std::get_if<compiled::DialogueSpeakerExpressionCue>(&cue);
        if (!expression || !expression->position.end)
            continue;
        const auto placement = resolved_dialogue_cue_placement(cue, project, locale, message);
        if (!placement.end)
            continue;
        if (!map)
            map = displayed_text_map(project, locale, text);
        const double begin = map->progress(placement.start);
        const double end = map->progress(*placement.end);
        const auto contains = [&](double progress) { return begin <= progress && progress < end; };
        if (voice && begin < voice->end && voice->begin < end) {
            if (contains(voice->position))
                return expression;
        } else if (!revealed && contains(reveal)) {
            revealed = expression;
        }
    }
    return revealed;
}

} // namespace noveltea::core
