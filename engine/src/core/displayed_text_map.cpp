#include <noveltea/core/displayed_text.hpp>

#include <algorithm>
#include <limits>
#include <type_traits>
#include <utility>
#include <variant>

namespace noveltea::core {

std::size_t authored_message_length(const compiled::LocalizationEntry& entry, TextMarkup markup)
{
    const bool has_arguments = !entry.arguments.empty();
    if (!entry.pattern)
        return authored_message_units(entry.value, has_arguments, markup).size();
    auto shortest = std::numeric_limits<std::size_t>::max();
    for (const auto& node : entry.pattern->nodes)
        if (node.kind == compiled::MessagePatternNodeKind::Text)
            shortest =
                std::min(shortest, authored_message_units(node.text, has_arguments, markup).size());
    return shortest == std::numeric_limits<std::size_t>::max() ? 0 : shortest;
}

DisplayedTextMap DisplayedTextMap::identity(std::string_view text, TextMarkup markup)
{
    std::vector<std::size_t> boundaries(displayed_grapheme_count(text, markup) + 1);
    for (std::size_t index = 0; index < boundaries.size(); ++index)
        boundaries[index] = index;
    return DisplayedTextMap(std::move(boundaries));
}

std::optional<DisplayedTextMap> DisplayedTextMap::message(const MessageRealizer& realizer,
                                                          const MessageRealizationRequest& request)
{
    std::vector<std::string> atoms;
    const auto authored = realizer.realize_with_argument_atoms(request, atoms);
    if (!authored)
        return std::nullopt;
    const auto document = displayed_document(authored->text, request.markup);
    std::vector<std::size_t> boundaries{0};
    std::size_t atom = 0;
    for (const auto& run : document.runs) {
        const auto base = boundaries.back();
        if (run.icon) {
            boundaries.push_back(base + 1);
            continue;
        }
        // Expand the atoms first: an argument can join the grapheme beside it.
        std::string realized;
        std::vector<std::size_t> ends;
        const auto starts = rich_text_grapheme_starts(run.text);
        for (std::size_t index = 0; index < starts.size(); ++index) {
            const auto end = index + 1 < starts.size() ? starts[index + 1] : run.text.size();
            const auto unit = std::string_view(run.text).substr(starts[index], end - starts[index]);
            if (atom < atoms.size() && unit.starts_with(kMessageArgumentAtom)) {
                realized += atoms[atom++];
                realized += unit.substr(kMessageArgumentAtom.size());
            } else {
                realized += unit;
            }
            ends.push_back(realized.size());
        }
        const auto realized_starts = rich_text_grapheme_starts(realized);
        for (const auto end : ends)
            boundaries.push_back(
                base + static_cast<std::size_t>(std::ranges::lower_bound(realized_starts, end) -
                                                realized_starts.begin()));
    }
    return DisplayedTextMap(std::move(boundaries));
}

std::size_t DisplayedTextMap::realized_boundary(std::uint64_t authored) const noexcept
{
    return m_boundaries[static_cast<std::size_t>(
        std::min<std::uint64_t>(authored, m_boundaries.size() - 1))];
}

double DisplayedTextMap::progress(std::uint64_t authored) const noexcept
{
    return realized_length() == 0 ? 0.0
                                  : static_cast<double>(realized_boundary(authored)) /
                                        static_cast<double>(realized_length());
}

DialogueCuePlacementInput dialogue_cue_placement(const compiled::DialogueSemanticCue& cue)
{
    return std::visit(
        [](const auto& value) {
            using Cue = std::decay_t<decltype(value)>;
            auto kind = DialogueCuePlacementKind::Event;
            if constexpr (std::is_same_v<Cue, compiled::DialogueVoiceCue>)
                kind = DialogueCuePlacementKind::Voice;
            else if constexpr (std::is_same_v<Cue, compiled::DialogueSpeakerExpressionCue>)
                kind = DialogueCuePlacementKind::SpeakerExpression;
            return DialogueCuePlacementInput{kind, value.position.start, value.position.end,
                                             value.position.order};
        },
        cue);
}

} // namespace noveltea::core
