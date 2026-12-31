#include <noveltea/core/displayed_text.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace noveltea::core;
using Kind = DialogueCuePlacementKind;
using Error = DialogueCuePlacementError;

namespace {

std::vector<DialogueCuePlacementIssue> check(std::vector<DialogueCuePlacementInput> cues,
                                             std::optional<std::size_t> length = 20,
                                             bool source_ordered = false)
{
    return validate_dialogue_cue_placements(cues, length, source_ordered);
}

} // namespace

TEST_CASE("displayed units ignore markup and count graphemes, icons and atomic arguments")
{
    struct Case {
        const char* source;
        TextMarkup markup;
        std::size_t length;
    };
    const std::vector<Case> cases{
        {"", TextMarkup::Plain, 0},
        {"e\xcc\x81tude", TextMarkup::Plain, 5},
        // One family emoji and one flag.
        {"\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7"
         "\xf0\x9f\x87\xa7\xf0\x9f\x87\xb7!",
         TextMarkup::Plain, 3},
        // Hebrew with a point mark, counted in logical order.
        {"a \xd7\xa9\xd7\x81\xd7\x9c", TextMarkup::Plain, 4},
        {"[b]Hi[/b]", TextMarkup::Plain, 9},
        {"[b]Hi[/b][wait] [[x]]", TextMarkup::ActiveText, 6},
        {"A[icon=coin]B", TextMarkup::ActiveText, 3},
        {R"([say="Doctor"]Dr.[/say] No)", TextMarkup::ActiveText, 6},
        {"One[page]Two", TextMarkup::ActiveText, 6},
        {"Hi {name}!", TextMarkup::Plain, 5},
        {"{{x}} {name}", TextMarkup::Plain, 5},
        {"{{x}}", TextMarkup::Plain, 5},
    };
    for (const auto& item : cases) {
        CAPTURE(item.source);
        CHECK(authored_message_units(item.source, message_has_arguments(item.source), item.markup)
                  .size() == item.length);
    }
}

TEST_CASE("displayed text map expands Message arguments to their realized graphemes")
{
    compiled::Localization localization;
    localization.source_locale = localization.default_locale = "en";
    localization.locales = {{.locale = "en", .supported = true}};
    compiled::LocalizationEntry entry;
    entry.message_id = 7;
    entry.value = "Hi [b]{name}[/b][page]{name}!";
    entry.arguments = {{"name", compiled::MessageArgumentType::Printable}};
    localization.catalogs = {{"en", {entry}}};
    const MessageRealizer realizer(localization);

    const auto map = DisplayedTextMap::message(
        realizer, {7, "en", {{"name", std::string("[Zoe\xcc\x88]")}}, TextMarkup::ActiveText});
    REQUIRE(map);
    CHECK(map->authored_length() == 6);
    CHECK(map->realized_length() == 14);
    CHECK(map->realized_boundary(3) == 3);
    CHECK(map->realized_boundary(4) == 8);
    CHECK(map->realized_boundary(5) == 13);
    CHECK(map->progress(6) == 1.0);
    CHECK(map->progress(99) == 1.0);
    CHECK(authored_message_length(entry, TextMarkup::ActiveText) == 6);

    // An empty value collapses the unit, and a combining value joins the text before it.
    const auto empty = DisplayedTextMap::message(
        realizer, {7, "en", {{"name", std::string{}}}, TextMarkup::ActiveText});
    REQUIRE(empty);
    CHECK(empty->realized_length() == 4);
    CHECK(empty->realized_boundary(4) == 3);

    entry.value = "e{name}!";
    localization.catalogs = {{"en", {entry}}};
    const auto joined =
        DisplayedTextMap::message(realizer, {7, "en", {{"name", std::string("\xcc\x81")}}});
    REQUIRE(joined);
    CHECK(joined->realized_length() == 2);
    CHECK(joined->realized_boundary(1) == 1);
    CHECK(joined->realized_boundary(2) == 1);
}

TEST_CASE("Dialogue cue placements admit ordered points and supported spans")
{
    CHECK(check({{Kind::Voice, 0, 5, 0},
                 {Kind::Voice, 5, 20, 0},
                 {Kind::SpeakerExpression, 2, 8, 0},
                 {Kind::SpeakerExpression, 8, 9, 0},
                 {Kind::Event, 20, {}, 0},
                 {Kind::Event, 20, {}, 1}})
              .empty());
    CHECK(check({{Kind::Event, 0, 4, 0}}) ==
          std::vector{DialogueCuePlacementIssue{0, Error::UnsupportedSpan}});
    CHECK(check({{Kind::Voice, 4, 4, 0}}) ==
          std::vector{DialogueCuePlacementIssue{0, Error::InvalidSpan}});
    CHECK(check({{Kind::Voice, 4, 21, 0}}) ==
          std::vector{DialogueCuePlacementIssue{0, Error::OutOfRange}});
    CHECK(check({{Kind::Event, 21, {}, 0}}, std::nullopt).empty());
    CHECK(check({{Kind::Event, 3, {}, 0}, {Kind::Event, 3, {}, 0}}) ==
          std::vector{DialogueCuePlacementIssue{1, Error::DuplicatePosition}});
    CHECK(check({{Kind::Voice, 4, 9, 0}, {Kind::Voice, 1, 5, 0}}) ==
          std::vector{DialogueCuePlacementIssue{1, Error::OverlappingVoice}});
    CHECK(check({{Kind::SpeakerExpression, 4, 9, 0}, {Kind::SpeakerExpression, 8, 10, 0}}) ==
          std::vector{DialogueCuePlacementIssue{1, Error::OverlappingExpression}});

    // A translated Expression span moves freely; events and Voice spans do not.
    CHECK(
        check(
            {{Kind::SpeakerExpression, 9, 12, 0}, {Kind::Event, 3, {}, 0}, {Kind::Voice, 4, 8, 0}},
            20, true)
            .empty());
    CHECK(check({{Kind::Voice, 5, 8, 0}, {Kind::Voice, 0, 4, 0}}, 20, true) ==
          std::vector{DialogueCuePlacementIssue{1, Error::OutOfOrder}});
    CHECK(check({{Kind::SpeakerExpression, 5, {}, 0}, {Kind::Event, 0, {}, 0}}, 20, true) ==
          std::vector{DialogueCuePlacementIssue{1, Error::OutOfOrder}});
}
