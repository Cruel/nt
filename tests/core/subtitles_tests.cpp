#include <noveltea/core/rich_text.hpp>
#include <noveltea/core/subtitles.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace noveltea::core;

namespace {

void check_safe_for_active_text(const SubtitleTrack& track)
{
    for (const auto& cue : track.cues) {
        const auto doc = parse_rich_text(cue.text, {.static_text = true});
        INFO("Cue rich text: " << cue.text);
        CHECK(doc.diagnostics.empty());
    }
}

} // namespace

TEST_CASE("SRT parsing handles valid cues, CRLF, BOM, safe inline tags, and entities")
{
    const std::string srt = "\xEF\xBB\xBF"
                            "1\r\n"
                            "00:00:00,000 --> 00:00:02,500\r\n"
                            "<i>Hello</i> &amp; <b>world</b>!\r\n"
                            "Line &lt;two&gt; &quot;quoted&quot; &apos;ok&apos;&nbsp;end\r\n"
                            "\r\n"
                            "2\r\n"
                            "00:00:02,500 --> 00:00:04,000\r\n"
                            "<u>Second</u><br/><s>cue</s>\r\n";

    auto parsed = parse_subtitle_track(srt, SubtitleFormat::Srt, "intro.srt");
    REQUIRE(parsed.has_value());
    CHECK(parsed.value().warnings.empty());
    const auto& track = parsed.value().track;
    CHECK(track.format == SubtitleFormat::Srt);
    REQUIRE(track.cues.size() == 2);
    CHECK(track.cues[0].start_ms == 0);
    CHECK(track.cues[0].end_ms == 2500);
    CHECK(track.cues[0].text == "[i]Hello[/i] & [b]world[/b]!\nLine <two> \"quoted\" 'ok' end");
    CHECK(track.cues[0].plain_text == "Hello & world!\nLine <two> \"quoted\" 'ok' end");
    CHECK(track.cues[1].start_ms == 2500);
    CHECK(track.cues[1].end_ms == 4000);
    CHECK(track.cues[1].text == "[u]Second[/u]\n[s]cue[/s]");
    CHECK(track.cues[1].plain_text == "Second\ncue");
    check_safe_for_active_text(track);
}

TEST_CASE("WebVTT parsing handles headers, NOTE, STYLE/REGION warnings, and cue settings")
{
    const std::string vtt = "WEBVTT - Intro Subtitles\n"
                            "Kind: captions\n"
                            "\n"
                            "NOTE This comment is ignored.\n"
                            "\n"
                            "STYLE\n"
                            "::cue { color: yellow; }\n"
                            "\n"
                            "REGION\n"
                            "id:top\n"
                            "\n"
                            "cue-one\n"
                            "00:01.000 --> 00:03.250 align:center line:80%\n"
                            "Short timestamp cue\n"
                            "\n"
                            "01:00:00.000 --> 01:00:05.500\n"
                            "<v Alice>Long timestamp cue</v>\n";

    auto parsed = parse_subtitle_track(vtt, SubtitleFormat::WebVtt, "intro.vtt");
    REQUIRE(parsed.has_value());
    const auto& track = parsed.value().track;
    CHECK(track.format == SubtitleFormat::WebVtt);
    REQUIRE(track.cues.size() == 2);
    CHECK(track.cues[0].start_ms == 1000);
    CHECK(track.cues[0].end_ms == 3250);
    CHECK(track.cues[0].plain_text == "Short timestamp cue");
    CHECK(track.cues[1].start_ms == 3600000);
    CHECK(track.cues[1].end_ms == 3605500);
    CHECK(track.cues[1].plain_text == "Long timestamp cue");
    CHECK(parsed.value().warnings.size() == 3);
    check_safe_for_active_text(track);
}

TEST_CASE("Subtitle markup sanitizer escapes ActiveText brackets and strips unsafe tags")
{
    const std::string srt =
        "1\n"
        "00:00:00,000 --> 00:00:02,000\n"
        "[obj=door]Hi[/obj] [fx=glow]boom[/fx] [icon=star] [page] [pause 500] [nw]\n"
        "\n"
        "2\n"
        "00:00:02,000 --> 00:00:04,000\n"
        "<script>alert(1)</script><style>.x{}</style><font color=\"#fff\"><i>Unclosed</font></b>\n";

    auto parsed = parse_subtitle_track(srt, SubtitleFormat::Srt, "unsafe.srt");
    REQUIRE(parsed.has_value());
    const auto& track = parsed.value().track;
    REQUIRE(track.cues.size() == 2);
    CHECK(track.cues[0].plain_text ==
          "[obj=door]Hi[/obj] [fx=glow]boom[/fx] [icon=star] [page] [pause 500] [nw]");
    CHECK(track.cues[0].text.find("[[obj=door]]") != std::string::npos);
    CHECK(track.cues[1].plain_text == "Unclosed");
    CHECK(track.cues[1].text == "[i]Unclosed[/i]");
    CHECK_FALSE(parsed.value().warnings.empty());
    check_safe_for_active_text(track);
}

TEST_CASE("Subtitle parser rejects malformed cues, bad encodings, and oversized inputs")
{
    SECTION("malformed SRT timing and reversed timestamps")
    {
        const std::string bad = "1\n"
                                "00:00:02,000 --> 00:00:01,000\n"
                                "Backwards\n";
        auto result = parse_subtitle_track(bad, SubtitleFormat::Srt, "bad.srt");
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().front().code == "subtitle.invalid_timing");
        CHECK(result.error().front().json_pointer == "/line/2");
    }

    SECTION("SRT rejects WebVTT period separator and empty cues")
    {
        const std::string period = "1\n"
                                   "00:00:00.000 --> 00:00:01.000\n"
                                   "Wrong sep\n";
        CHECK_FALSE(parse_subtitle_track(period, SubtitleFormat::Srt, "period.srt"));

        const std::string empty_cue = "1\n"
                                      "00:00:00,000 --> 00:00:01,000\n"
                                      "\n";
        auto empty_result = parse_subtitle_track(empty_cue, SubtitleFormat::Srt, "empty.srt");
        REQUIRE_FALSE(empty_result.has_value());
        CHECK(empty_result.error().front().code == "subtitle.empty_cue");
    }

    SECTION("WebVTT requires WEBVTT header and blank line")
    {
        CHECK_FALSE(parse_subtitle_track("00:00.000 --> 00:01.000\nHi\n", SubtitleFormat::WebVtt));
        CHECK_FALSE(
            parse_subtitle_track("WEBVTT\n00:00.000 --> 00:01.000\nHi\n", SubtitleFormat::WebVtt));
    }

    SECTION("oversized subtitle input is rejected")
    {
        std::string oversized(kMaxSubtitleFileBytes + 1u, 'a');
        auto result = parse_subtitle_track(oversized, SubtitleFormat::Srt, "huge.srt");
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().front().code == "subtitle.file_too_large");
    }

    SECTION("invalid UTF-8 and non-UTF-8 BOMs are rejected")
    {
        const std::string utf16 = "\xFF\xFEW\0E\0B\0V\0T\0T\0";
        auto bom_result = parse_subtitle_track(utf16, SubtitleFormat::WebVtt, "utf16.vtt");
        REQUIRE_FALSE(bom_result.has_value());
        CHECK(bom_result.error().front().code == "subtitle.unsupported_encoding");

        const std::string bad_utf8 = "WEBVTT\n\n00:00.000 --> 00:01.000\n\xC3\x28\n";
        auto utf8_result = parse_subtitle_track(bad_utf8, SubtitleFormat::WebVtt, "bad.vtt");
        REQUIRE_FALSE(utf8_result.has_value());
        CHECK(utf8_result.error().front().code == "subtitle.invalid_utf8");

        const std::string nul_byte("WEBVTT\n\n00:00.000 --> 00:01.000\nA\0B\n", 37);
        auto nul_result = parse_subtitle_track(nul_byte, SubtitleFormat::WebVtt, "nul.vtt");
        REQUIRE_FALSE(nul_result.has_value());
        CHECK(nul_result.error().front().code == "subtitle.invalid_utf8");
    }
}

TEST_CASE("Active subtitle lookup honors half-open cue boundaries and overlaps")
{
    SubtitleTrack track{
        .format = SubtitleFormat::Srt,
        .cues =
            {
                {.start_ms = 1000, .end_ms = 2000, .text = "First", .plain_text = "First"},
                {.start_ms = 2000, .end_ms = 4000, .text = "Second", .plain_text = "Second"},
                {.start_ms = 3000, .end_ms = 3500, .text = "Overlap", .plain_text = "Overlap"},
            },
    };
    CHECK(active_subtitle_text_at(track, 999).empty());
    CHECK(active_subtitle_text_at(track, 1000).plain_text == "First");
    CHECK(active_subtitle_text_at(track, 1999).plain_text == "First");
    CHECK(active_subtitle_text_at(track, 2000).plain_text == "Second");
    CHECK(active_subtitle_text_at(track, 3000).plain_text == "Second\nOverlap");
    CHECK(active_subtitle_text_at(track, 3500).plain_text == "Second");
    CHECK(active_subtitle_text_at(track, 4000).empty());
}

TEST_CASE("detect_subtitle_format detects SRT and WebVTT by extension or header")
{
    CHECK(detect_subtitle_format("captions/intro.srt") == SubtitleFormat::Srt);
    CHECK(detect_subtitle_format("captions/intro.VTT") == SubtitleFormat::WebVtt);
    CHECK(detect_subtitle_format("noext", "WEBVTT\n\n") == SubtitleFormat::WebVtt);
    CHECK_FALSE(detect_subtitle_format("notes.txt", "hello world").has_value());
}
