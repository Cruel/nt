#include <noveltea/active_text.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace noveltea;
using namespace noveltea::core;

TEST_CASE("ActiveTextFrame reveals an inline icon as one atomic glyph unit")
{
    const auto document = parse_rich_text("A[icon=coin]B");
    const auto frame = build_active_text_frame(document, {.reveal_progress = 2.0f / 3.0f});
    CHECK(frame.total_glyphs == 3);
    CHECK(frame.visible_glyphs == 2);
    REQUIRE(frame.runs.size() == 2);
    REQUIRE(frame.runs.back().glyphs.size() == 1);
    CHECK(frame.runs.back().glyphs.front().text == kRichTextIconPlaceholder);
    CHECK(frame.runs.back().glyphs.front().glyph_index == 1);
}

TEST_CASE("ActiveTextFrame reveals UTF-8 glyphs without corrupting codepoint boundaries")
{
    const auto doc = parse_rich_text("[b]caf\xC3\xA9[/b]");

    const auto frame = build_active_text_frame(doc, ActiveTextOptions{.reveal_progress = 0.75f});

    CHECK(frame.total_glyphs == 4);
    CHECK(frame.visible_glyphs == 3);
    REQUIRE(frame.runs.size() == 1);
    REQUIRE(frame.runs[0].glyphs.size() == 3);
    CHECK(frame.runs[0].glyphs[0].text == "c");
    CHECK(frame.runs[0].glyphs[2].text == "f");
    CHECK((frame.runs[0].glyphs[0].style.font_style & FontBold) != 0);
}

TEST_CASE("ActiveTextFrame reveals grapheme clusters without splitting combining marks")
{
    const auto doc = parse_rich_text("e\xCC\x81x");

    const auto frame = build_active_text_frame(doc, ActiveTextOptions{.reveal_progress = 0.5f});

    CHECK(frame.total_glyphs == 2);
    CHECK(frame.visible_glyphs == 1);
    REQUIRE(frame.runs.size() == 1);
    REQUIRE(frame.runs[0].glyphs.size() == 1);
    CHECK(frame.runs[0].glyphs[0].text == "e\xCC\x81");
}

TEST_CASE("ActiveText direct shader markup is rejected")
{
    const auto doc = parse_rich_text("[shader f=frag v=vert]Wave[/shader]");

    CHECK_FALSE(doc.diagnostics.empty());
}

TEST_CASE("ActiveTextFrame preserves explicit object links without activating escaped shorthand")
{
    const auto doc = parse_rich_text("[obj=key-object]Key[/obj] [[Key|missing]]");

    const auto frame = build_active_text_frame(doc);

    REQUIRE(frame.runs.size() == 2);
    CHECK(frame.runs[0].glyphs[0].style.object_id == "key-object");
    CHECK(frame.runs[1].glyphs.back().style.object_id.empty());
}

TEST_CASE("ActiveTextFrame preserves material metadata from [fx] tag")
{
    const auto doc = parse_rich_text("[fx=my_material][obj=key-object]Key[/obj][/fx]");

    const auto frame = build_active_text_frame(doc);

    REQUIRE(frame.runs.size() == 1);
    REQUIRE(frame.runs[0].glyphs.size() == 3);
    const auto& glyph = frame.runs[0].glyphs[0];
    CHECK(glyph.style.object_id == "key-object");
    CHECK(glyph.style.material_id == "my_material");
}

TEST_CASE("ActiveTextFrame preserves Material binding and authored color independent of time")
{
    const auto doc = parse_rich_text("[fx=shake][color=#ff000080]a[/color][/fx]");
    const auto early = build_active_text_frame(doc, ActiveTextOptions{.time_seconds = 0.25});
    const auto late = build_active_text_frame(doc, ActiveTextOptions{.time_seconds = 1.0});
    REQUIRE(early.runs.size() == 1);
    REQUIRE(late.runs.size() == 1);
    const auto& a = early.runs[0].glyphs[0];
    const auto& b = late.runs[0].glyphs[0];
    CHECK(a.style.material_id == "shake");
    CHECK(b.style.material_id == a.style.material_id);
    CHECK(a.alpha == Catch::Approx(128.0f / 255.0f));
    CHECK(b.alpha == a.alpha);
}
