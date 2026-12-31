#pragma once

#include <noveltea/core/displayed_text.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>

// Reads authored cue placements for the shared displayed-text rules. Positions must already have
// their contract defaults. Validation keeps member order and lowering does not, so both JSON types
// are accepted.
namespace noveltea::authoring {

template<class Json>
[[nodiscard]] core::DialogueCuePlacementInput dialogue_cue_placement(const Json& cue)
{
    const auto& position = cue.at("position");
    core::DialogueCuePlacementInput result;
    result.kind = cue.at("kind") == "voice" ? core::DialogueCuePlacementKind::Voice
                  : cue.at("kind") == "speaker-expression"
                      ? core::DialogueCuePlacementKind::SpeakerExpression
                      : core::DialogueCuePlacementKind::Event;
    result.start = position.at("start").template as<std::uint64_t>();
    result.order = position.at("order").template as<std::uint64_t>();
    if (position.contains("end"))
        result.end = position.at("end").template as<std::uint64_t>();
    return result;
}

[[nodiscard]] inline std::string dialogue_cue_placement_code(core::DialogueCuePlacementError error)
{
    switch (error) {
    case core::DialogueCuePlacementError::UnsupportedSpan:
        return "dialogue.cue.span-unsupported";
    case core::DialogueCuePlacementError::InvalidSpan:
        return "dialogue.cue.span-invalid";
    case core::DialogueCuePlacementError::OutOfRange:
        return "dialogue.cue.out-of-range";
    case core::DialogueCuePlacementError::DuplicatePosition:
        return "dialogue.cue.position-duplicate";
    case core::DialogueCuePlacementError::OverlappingVoice:
    case core::DialogueCuePlacementError::OverlappingExpression:
        return "dialogue.cue.span-overlap";
    case core::DialogueCuePlacementError::OutOfOrder:
        return "dialogue.cue.out-of-order";
    }
    return "dialogue.cue.invalid";
}

// Sorts by start, order and ID.
template<class Json>
[[nodiscard]] bool dialogue_cue_source_order(const Json& left, const Json& right)
{
    const auto key = [](const Json& cue) {
        const auto& position = cue.at("position");
        return std::tuple(position.at("start").template as<std::uint64_t>(),
                          position.at("order").template as<std::uint64_t>(),
                          cue.at("id").template as<std::string>());
    };
    return key(left) < key(right);
}

[[nodiscard]] inline std::size_t dialogue_text_length(std::string_view text,
                                                      std::string_view markup)
{
    return core::authored_message_units(text, core::message_has_arguments(text),
                                        markup == "active-text" ? core::TextMarkup::ActiveText
                                                                : core::TextMarkup::Plain)
        .size();
}

template<class Json>
[[nodiscard]] std::size_t shortest_pattern_leaf(const Json& pattern, std::string_view markup)
{
    if (pattern.at("kind") == "text")
        return dialogue_text_length(pattern.at("text").template as<std::string>(), markup);
    auto shortest = std::numeric_limits<std::size_t>::max();
    for (const auto& branch : pattern.at("cases").object_range())
        shortest = std::min(shortest, shortest_pattern_leaf(branch.value(), markup));
    return shortest;
}

// Measures `message[text_key]`, or the shortest leaf of `message.pattern`.
template<class Json>
[[nodiscard]] std::size_t dialogue_message_length(const Json& message, std::string_view text_key,
                                                  std::string_view markup)
{
    if (message.contains("pattern"))
        return shortest_pattern_leaf(message.at("pattern"), markup);
    return dialogue_text_length(message.at(text_key).template as<std::string>(), markup);
}

} // namespace noveltea::authoring
