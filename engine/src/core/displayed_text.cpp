#include <noveltea/core/displayed_text.hpp>

#include <algorithm>
#include <utility>

namespace noveltea::core {
namespace {

bool is_argument_name(std::string_view name)
{
    const auto letter = [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
    };
    return !name.empty() && letter(name.front()) && std::ranges::all_of(name, [&](char c) {
        return letter(c) || (c >= '0' && c <= '9') || c == '-';
    });
}

// Replaces placeholders with one noncharacter each and resolves brace escapes.
std::string atomize_arguments(std::string_view source, bool& found,
                              std::string_view atom = kMessageArgumentAtom)
{
    std::string output;
    found = false;
    for (std::size_t index = 0; index < source.size();) {
        const char ch = source[index];
        if ((ch == '{' || ch == '}') && index + 1 < source.size() && source[index + 1] == ch) {
            output.push_back(ch);
            index += 2;
            continue;
        }
        if (ch == '{') {
            const auto close = source.find('}', index + 1);
            if (close != std::string_view::npos &&
                is_argument_name(source.substr(index + 1, close - index - 1))) {
                output += atom;
                found = true;
                index = close + 1;
                continue;
            }
        }
        output.push_back(ch);
        ++index;
    }
    return output;
}

} // namespace

RichTextDocument displayed_document(std::string_view text, TextMarkup markup)
{
    return markup == TextMarkup::ActiveText ? parse_rich_text(text)
                                            : parse_rich_text(escape_rich_text_literal(text));
}

std::size_t displayed_grapheme_count(const RichTextDocument& document)
{
    std::size_t count = 0;
    for (const auto& run : document.runs)
        count += run.icon ? 1 : rich_text_grapheme_starts(run.text).size();
    return count;
}

std::size_t displayed_grapheme_count(std::string_view text, TextMarkup markup)
{
    return displayed_grapheme_count(displayed_document(text, markup));
}

bool message_has_arguments(std::string_view source)
{
    bool found = false;
    (void)atomize_arguments(source, found);
    return found;
}

std::string authored_message_preview_text(std::string_view source)
{
    bool found = false;
    return atomize_arguments(source, found, "…");
}

RichTextDocument authored_message_document(std::string_view source, bool has_arguments,
                                           TextMarkup markup)
{
    bool found = false;
    return displayed_document(
        has_arguments ? atomize_arguments(source, found) : std::string(source), markup);
}

std::vector<std::string> authored_message_units(std::string_view source, bool has_arguments,
                                                TextMarkup markup)
{
    const auto document = authored_message_document(source, has_arguments, markup);
    std::vector<std::string> units;
    for (const auto& run : document.runs) {
        const auto starts = rich_text_grapheme_starts(run.text);
        for (std::size_t index = 0; index < starts.size(); ++index) {
            const auto end = index + 1 < starts.size() ? starts[index + 1] : run.text.size();
            units.push_back(run.text.substr(starts[index], end - starts[index]));
        }
    }
    return units;
}

std::string_view dialogue_cue_placement_message(DialogueCuePlacementError error)
{
    switch (error) {
    case DialogueCuePlacementError::UnsupportedSpan:
        return "Only speaker Expression and Voice cues support spans.";
    case DialogueCuePlacementError::InvalidSpan:
        return "Cue span end must be greater than its start.";
    case DialogueCuePlacementError::OutOfRange:
        return "Cue position exceeds the displayed text length.";
    case DialogueCuePlacementError::DuplicatePosition:
        return "Two cues share the same start and order.";
    case DialogueCuePlacementError::OverlappingVoice:
        return "Voice spans must not overlap.";
    case DialogueCuePlacementError::OverlappingExpression:
        return "Speaker Expression spans must not overlap.";
    case DialogueCuePlacementError::OutOfOrder:
        return "Point and Voice cues must keep their source order.";
    }
    return {};
}

std::vector<DialogueCuePlacementIssue>
validate_dialogue_cue_placements(std::span<const DialogueCuePlacementInput> cues,
                                 std::optional<std::size_t> length, bool source_ordered)
{
    std::vector<DialogueCuePlacementIssue> issues;
    const auto position = [&](std::size_t index) {
        return std::pair{cues[index].start, cues[index].order};
    };
    std::optional<std::size_t> previous_event;
    for (std::size_t index = 0; index < cues.size(); ++index) {
        const auto& cue = cues[index];
        if (cue.end && cue.kind == DialogueCuePlacementKind::Event)
            issues.push_back({index, DialogueCuePlacementError::UnsupportedSpan});
        if (cue.end && *cue.end <= cue.start)
            issues.push_back({index, DialogueCuePlacementError::InvalidSpan});
        if (length && std::max(cue.start, cue.end.value_or(0)) > *length)
            issues.push_back({index, DialogueCuePlacementError::OutOfRange});
        bool duplicate = false;
        for (std::size_t other = 0; other < index; ++other) {
            const auto& previous = cues[other];
            duplicate |= position(other) == position(index);
            if (cue.end && previous.end && cue.kind == previous.kind &&
                cue.kind != DialogueCuePlacementKind::Event && cue.start < *previous.end &&
                previous.start < *cue.end)
                issues.push_back({index, cue.kind == DialogueCuePlacementKind::Voice
                                             ? DialogueCuePlacementError::OverlappingVoice
                                             : DialogueCuePlacementError::OverlappingExpression});
        }
        if (duplicate)
            issues.push_back({index, DialogueCuePlacementError::DuplicatePosition});
        if (cue.temporary())
            continue;
        if (source_ordered && !duplicate && previous_event &&
            position(index) < position(*previous_event))
            issues.push_back({index, DialogueCuePlacementError::OutOfOrder});
        previous_event = index;
    }
    return issues;
}

} // namespace noveltea::core
