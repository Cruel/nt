#include <noveltea/core/dialogue_cues.hpp>
#include <noveltea/core/session_state.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>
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

struct DialogueVoiceSample {
    std::size_t revealed_graphemes;
    double begin;
    double end;
    double position;
};

std::optional<DialogueVoiceSample>
sample_speech_voice(const DisplayedTextMap& map, const DialogueSpeechVoice& voice, double time_ms)
{
    if (!std::isfinite(time_ms) || voice.markers.empty() || voice.end <= voice.start ||
        voice.end > map.authored_length() || voice.end - voice.start != voice.display_length)
        return std::nullopt;
    const double grapheme = reveal_timing_position(voice.markers, time_ms);
    const auto whole = static_cast<std::uint64_t>(grapheme);
    const auto boundary = voice.start + whole;
    const double low = map.progress(boundary);
    const double high = map.progress(std::min(boundary + 1, voice.end));
    return DialogueVoiceSample{map.realized_boundary(boundary), map.progress(voice.start),
                               map.progress(voice.end), low + (high - low) * (grapheme - whole)};
}

const compiled::DialogueSpeakerExpressionCue*
resolve_expression_span(const DisplayedTextMap& map,
                        std::span<const PlacedDialogueExpression> expressions, double reveal,
                        const DialogueVoiceSample* voice)
{
    const compiled::DialogueSpeakerExpressionCue* revealed = nullptr;
    for (const auto& [cue, placement] : expressions) {
        if (!placement.end || *placement.end > map.authored_length())
            continue;
        const double begin = map.progress(placement.start);
        const double end = map.progress(*placement.end);
        const auto contains = [&](double progress) { return begin <= progress && progress < end; };
        if (voice && begin < voice->end && voice->begin < end) {
            if (contains(voice->position))
                return cue;
        } else if (!revealed && contains(reveal)) {
            revealed = cue;
        }
    }
    return revealed;
}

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

DialogueSpeechSample evaluate_dialogue_speech(const DisplayedTextMap& map,
                                              const DialogueSpeechVoice& voice,
                                              std::span<const PlacedDialogueExpression> expressions,
                                              double time_ms, DialogueSpeechRevealMode mode)
{
    if (!valid_reveal_timing_markers(voice.markers, prepared_speech_max_duration_ms,
                                     voice.display_length))
        return {};
    const auto sample = sample_speech_voice(map, voice, time_ms);
    if (!sample)
        return {};
    const auto length = map.realized_length();
    DialogueSpeechSample result{
        .revealed_graphemes =
            mode == DialogueSpeechRevealMode::Ordinary ? sample->revealed_graphemes : length,
    };
    const PlacedDialogueExpression* point = nullptr;
    for (const auto& candidate : expressions) {
        const auto& placement = candidate.placement;
        if (placement.end || placement.start > map.authored_length() ||
            map.realized_boundary(placement.start) > result.revealed_graphemes)
            continue;
        if (!point || std::tie(placement.start, placement.order) >=
                          std::tie(point->placement.start, point->placement.order))
            point = &candidate;
    }
    if (point)
        result.baseline = point->cue;
    const double reveal =
        length == 0 ? 0.0 : static_cast<double>(result.revealed_graphemes) / length;
    result.span = resolve_expression_span(map, expressions, reveal, &*sample);
    return result;
}

std::optional<LineVoicePosition>
sample_line_voice(const CompiledProject& project, const SessionState& state,
                  std::string_view locale, const DialogueCueId& voice_cue,
                  const std::optional<DialogueCueId>& next_voice_cue, AudioOperationId operation,
                  const PreparedSpeech& speech, double time_ms)
{
    const auto* frame = foreground_line_frame(state);
    const auto* line = frame ? find_dialogue_line(project, *frame) : nullptr;
    if (!line)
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
    const auto sample = sample_speech_voice(
        map, {placement.start, end, track->display_length, track->markers}, time_ms);
    if (!sample)
        return std::nullopt;

    LineVoicePosition result{.frame = frame->frame_id,
                             .dialogue = frame->dialogue,
                             .segment = line->id,
                             .text_locale = std::string(locale),
                             .operation = operation,
                             .begin = sample->begin,
                             .end = sample->end,
                             .position = sample->position,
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
    std::vector<PlacedDialogueExpression> expressions;
    for (const auto& cue : line->cues) {
        const auto* expression = std::get_if<compiled::DialogueSpeakerExpressionCue>(&cue);
        if (!expression || !expression->position.end)
            continue;
        const auto placement = resolved_dialogue_cue_placement(cue, project, locale, message);
        expressions.push_back({expression, placement});
    }
    if (expressions.empty())
        return nullptr;
    const auto map = displayed_text_map(project, locale, text);
    const auto sample =
        voice ? std::optional(DialogueVoiceSample{0, voice->begin, voice->end, voice->position})
              : std::nullopt;
    return resolve_expression_span(map, expressions, frame->position.reveal_progress,
                                   sample ? &*sample : nullptr);
}

} // namespace noveltea::core
