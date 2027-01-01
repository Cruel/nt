#pragma once
#ifndef NOVELTEA_CORE_DISPLAYED_TEXT_HPP
#define NOVELTEA_CORE_DISPLAYED_TEXT_HPP

#include "noveltea/core/message_realization.hpp"
#include "noveltea/core/rich_text.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::core {

// Parses `text` as the presenter shows it; markup in plain text is literal.
[[nodiscard]] RichTextDocument displayed_document(std::string_view text, TextMarkup markup);

// Displayed units are the logical graphemes of a parsed document, counted per run in reading order.
// Icons count once; markup, pacing and page breaks count nothing.
[[nodiscard]] std::size_t displayed_grapheme_count(const RichTextDocument& document);
[[nodiscard]] std::size_t displayed_grapheme_count(std::string_view text, TextMarkup markup);

// Braces are Message syntax only when the Message declares arguments, as in realization.
[[nodiscard]] bool message_has_arguments(std::string_view source);

// Renders each authored argument as one visible unit in detached previews.
[[nodiscard]] std::string authored_message_preview_text(std::string_view source);

// An authored Message with each `{argument}` replaced by one placeholder character.
[[nodiscard]] RichTextDocument authored_message_document(std::string_view source,
                                                         bool has_arguments, TextMarkup markup);
// The displayed units of an authored Message, where each `{argument}` is one unit.
[[nodiscard]] std::vector<std::string>
authored_message_units(std::string_view source, bool has_arguments, TextMarkup markup);

// A pattern has the length of its shortest leaf, so an accepted coordinate exists in every
// realization.
[[nodiscard]] std::size_t authored_message_length(const compiled::LocalizationEntry& entry,
                                                  TextMarkup markup);

// Maps authored coordinates to displayed graphemes of one realized Message.
class DisplayedTextMap {
public:
    // Without arguments, authored and realized coordinates are the same.
    static DisplayedTextMap identity(std::string_view text, TextMarkup markup);
    static std::optional<DisplayedTextMap> message(const MessageRealizer& realizer,
                                                   const MessageRealizationRequest& request);

    [[nodiscard]] std::size_t authored_length() const noexcept { return m_boundaries.size() - 1; }
    [[nodiscard]] std::size_t realized_length() const noexcept { return m_boundaries.back(); }
    [[nodiscard]] std::size_t realized_boundary(std::uint64_t authored) const noexcept;
    // Uses the same ratio as the presenter, so an exactly reached boundary compares equal.
    [[nodiscard]] double progress(std::uint64_t authored) const noexcept;

private:
    explicit DisplayedTextMap(std::vector<std::size_t> boundaries)
        : m_boundaries(std::move(boundaries))
    {
    }
    std::vector<std::size_t> m_boundaries;
};

enum class DialogueCuePlacementKind : std::uint8_t {
    Event,
    Voice,
    SpeakerExpression
};

struct DialogueCuePlacementInput {
    DialogueCuePlacementKind kind = DialogueCuePlacementKind::Event;
    std::uint64_t start = 0;
    std::optional<std::uint64_t> end;
    std::uint64_t order = 0;

    // Temporary spans carry no durable event, so translations may move them freely.
    [[nodiscard]] bool temporary() const noexcept
    {
        return kind == DialogueCuePlacementKind::SpeakerExpression && end.has_value();
    }
};

enum class DialogueCuePlacementError : std::uint8_t {
    UnsupportedSpan,
    InvalidSpan,
    OutOfRange,
    DuplicatePosition,
    OverlappingVoice,
    OverlappingExpression,
    OutOfOrder
};

[[nodiscard]] DialogueCuePlacementInput
dialogue_cue_placement(const compiled::DialogueSemanticCue& cue);

struct DialogueCuePlacementIssue {
    std::size_t index = 0;
    DialogueCuePlacementError error = DialogueCuePlacementError::InvalidSpan;
    bool operator==(const DialogueCuePlacementIssue&) const = default;
};

[[nodiscard]] std::string_view dialogue_cue_placement_message(DialogueCuePlacementError error);

// Validates the cues of one Line. `length` is omitted when the text is unavailable. With
// `source_ordered`, cues are listed in source order and every durable event must keep it.
[[nodiscard]] std::vector<DialogueCuePlacementIssue>
validate_dialogue_cue_placements(std::span<const DialogueCuePlacementInput> cues,
                                 std::optional<std::size_t> length, bool source_ordered);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_DISPLAYED_TEXT_HPP
