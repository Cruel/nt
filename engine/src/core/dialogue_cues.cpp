#include <noveltea/core/dialogue_cues.hpp>
#include <noveltea/core/session_state.hpp>

#include <algorithm>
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

const compiled::DialogueSpeakerExpressionCue* active_expression_span(const CompiledProject& project,
                                                                     const SessionState& state,
                                                                     std::string_view locale)
{
    const auto* frame = state.flow_stack().empty()
                            ? nullptr
                            : std::get_if<DialogueFrame>(&state.flow_stack().back());
    if (!frame || frame->position.stage != DialogueFramePosition::Stage::ApplySegmentEffects)
        return nullptr;
    const auto* line = find_dialogue_line(project, *frame);
    if (!line)
        return nullptr;
    const auto text = state.presented_text();
    const auto message = dialogue_cue_message(*line, text);
    std::optional<DisplayedTextMap> map;
    for (const auto& cue : line->cues) {
        const auto* expression = std::get_if<compiled::DialogueSpeakerExpressionCue>(&cue);
        if (!expression || !expression->position.end)
            continue;
        const auto placement = resolved_dialogue_cue_placement(cue, project, locale, message);
        if (!placement.end)
            continue;
        if (!map)
            map = displayed_text_map(project, locale, text);
        const auto progress = frame->position.reveal_progress;
        if (map->progress(placement.start) <= progress && progress < map->progress(*placement.end))
            return expression;
    }
    return nullptr;
}

} // namespace noveltea::core
