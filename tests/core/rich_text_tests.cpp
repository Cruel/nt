#include <noveltea/core/rich_text.hpp>
#include <noveltea/core/rich_text_codec.hpp>

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <string_view>

using namespace noveltea::core;

TEST_CASE("Inline icons are atomic styled rich text runs")
{
    const auto doc = parse_rich_text(
        "[b][speed *2]A[icon=coin tint=#abc align=baseline scale=0.25]B[/speed][/b]");
    REQUIRE(doc.diagnostics.empty());
    REQUIRE(doc.runs.size() == 3);
    REQUIRE(doc.runs[1].icon);
    const auto& icon = *doc.runs[1].icon;
    CHECK(icon.asset_id.text() == "coin");
    CHECK(icon.scale == 0.25f);
    CHECK(icon.align == "baseline");
    CHECK(icon.tint == "#abc");
    CHECK(doc.runs[1].text == "\xef\xbf\xbc");
    CHECK(doc.plain_text == "A\xef\xbf\xbc"
                            "B");
    CHECK(doc.runs[1].style.font_style == FontBold);
    CHECK(doc.runs[1].speed == 2.0f);
    const auto pages = paginate_rich_text(doc, 1);
    REQUIRE(pages.size() == 3);
    CHECK(pages[1].plain_text == "\xef\xbf\xbc");
    REQUIRE(pages[1].runs[0].icon);
    RichTextDocument decoded;
    REQUIRE(decode_rich_text_document(encode_rich_text_document(doc), decoded));
    CHECK(decoded.runs[1].icon == doc.runs[1].icon);
    const auto static_doc = parse_rich_text("[icon=coin]", {.static_text = true});
    REQUIRE(static_doc.diagnostics.empty());
    REQUIRE(static_doc.runs.front().icon);
    CHECK(static_doc.runs.front().icon->scale == 1.0f);
    CHECK(static_doc.runs.front().icon->align == "center");
    CHECK(static_doc.runs.front().icon->tint == "none");
}

TEST_CASE("Inline icons fail closed and escaped arguments stay literal")
{
    for (const auto* value :
         {"[icon]", "[icon=]", "[icon=Bad]", "[icon=a/b]", "[icon=coin][/icon]", "[nw][icon=coin]",
          "[icon=coin scale=nan]", "[icon=coin scale=inf]", "[icon=coin scale=0.24]",
          "[icon=coin scale=4.01]", "[icon=coin align=top]", "[icon=coin tint=red]",
          "[icon=coin tint=#abcd]", "[icon=coin other=1]", "[icon=coin scale=1 scale=2]"}) {
        CAPTURE(value);
        const auto doc = parse_rich_text(value);
        REQUIRE_FALSE(doc.diagnostics.empty());
        CHECK(doc.diagnostics.front().code == "rich_text.invalid_tag");
        CHECK(doc.plain_text == value);
        CHECK_FALSE(doc.runs.front().icon);
    }
    const auto escaped = parse_rich_text(escape_rich_text_literal("[icon=coin]"));
    REQUIRE(escaped.diagnostics.empty());
    CHECK(escaped.plain_text == "[icon=coin]");
    CHECK_FALSE(escaped.runs.front().icon);
}

TEST_CASE("Static Stage Text admits formatting but not dialogue flow or interaction",
          "[stage-text]")
{
    const RichTextParseOptions options{.static_text = true};
    CHECK(parse_rich_text("[b]bold[/b] [style=title]title[/style]", options).diagnostics.empty());
    CHECK(parse_rich_text("[[wait]]", options).plain_text == "[wait]");
    for (const auto* content : {"[pause 1s]", "[wait]", "[page]", "[nw]", "[fast]",
                                "[speed 10]x[/speed]", "[obj=key]x[/obj]", "[speed 10][/speed]"})
        CHECK_FALSE(parse_rich_text(content, options).diagnostics.empty());
}

TEST_CASE("Rich text parser preserves BBCode v1 formatting semantics")
{
    auto doc =
        parse_rich_text("[b]bo[/b][i]ld[/i] [u]under[/u] [s]hit[/s] [color=#bed]color[/color] "
                        "[font=body][size=18]font[/size][/font]");

    REQUIRE(doc.plain_text == "bold under hit color font");
    REQUIRE(doc.runs.size() == 10);
    CHECK((doc.runs[0].style.font_style & FontBold) != 0);
    CHECK((doc.runs[1].style.font_style & FontBold) == 0);
    CHECK((doc.runs[1].style.font_style & FontItalic) != 0);
    CHECK((doc.runs[3].style.font_style & FontUnderlined) != 0);
    CHECK((doc.runs[5].style.font_style & FontStrikeThrough) != 0);
    CHECK(doc.runs[7].style.color.r == 0xbb);
    CHECK(doc.runs[7].style.color.g == 0xee);
    CHECK(doc.runs[7].style.color.b == 0xdd);
    CHECK(doc.runs[9].style.font_alias == "body");
    CHECK(doc.runs[9].style.font_size == 18);
}

TEST_CASE("Rich text single-argument long-form tags close by canonical tag name")
{
    const auto doc = parse_rich_text("[font=body]body[/font] default");

    REQUIRE(doc.runs.size() == 2u);
    CHECK(doc.runs[0].text == "body");
    CHECK(doc.runs[0].style.font_alias == "body");
    CHECK(doc.runs[1].text == " default");
    CHECK(doc.runs[1].style.font_alias.empty());
}

TEST_CASE("Rich text parser preserves semantic pacing and escaped brackets")
{
    const auto doc =
        parse_rich_text("[[key|undeclared]] [obj=object-id]key[/obj][pause 1500ms lock]"
                        "[page 1.5s][speed *2]fast[/speed][wait][fast][nw]");

    REQUIRE(doc.diagnostics.empty());
    CHECK(doc.plain_text == "[key|undeclared] keyfast");
    REQUIRE(doc.page_breaks.size() == 1);
    CHECK(doc.page_breaks[0].delay_ms == 1500);
    CHECK(doc.runs.front().style.object_id.empty());
    CHECK(doc.runs[1].style.object_id == "object-id");
    CHECK(doc.runs[2].beat == RichTextBeat::LockedPause);
    CHECK(doc.runs[2].duration_ms == 1500);
    CHECK(doc.runs[3].speed == 2.0f);
    CHECK_FALSE(doc.runs[3].absolute_speed);
    CHECK(doc.runs[4].beat == RichTextBeat::Wait);
    CHECK(doc.runs[5].beat == RichTextBeat::Fast);
    CHECK(doc.runs[6].beat == RichTextBeat::NoWait);
}

TEST_CASE("Rich text parser preserves literal newlines alongside semantic beats")
{
    const auto doc = parse_rich_text("A\n[pause 1s]B\n");
    REQUIRE(doc.diagnostics.empty());
    REQUIRE(doc.runs.size() == 3);
    CHECK(doc.plain_text == "A\nB\n");
    CHECK(doc.runs.front().text == "A\n");
    CHECK(doc.runs.back().text == "B\n");
}

TEST_CASE("Rich text parser accepts material ids with slash namespaces and rejects shader markup")
{
    const auto material = parse_rich_text("[fx=demo/active_text_default]material[/fx]");

    REQUIRE(material.plain_text == "material");
    bool found_material_run = false;
    for (const auto& run : material.runs) {
        if (run.text == "material") {
            CHECK(run.style.material_id == "demo/active_text_default");
            found_material_run = true;
        }
    }
    CHECK(found_material_run);

    const auto shader = parse_rich_text(
        "[shader v=demo/active_text_glow_shader f=demo/active_text_glow_shader]shader[/shader]");
    CHECK_FALSE(shader.diagnostics.empty());
}

TEST_CASE("Rich text material markup requires an explicit id and rejects duplicate attributes")
{
    const auto missing_id = parse_rich_text("[fx u_gain=1]text[/fx]");
    REQUIRE_FALSE(missing_id.diagnostics.empty());
    CHECK(missing_id.diagnostics.front().code == "rich_text.invalid_material_tag");
    CHECK(missing_id.diagnostics.front().severity == ErrorSeverity::Error);

    const auto duplicate = parse_rich_text("[fx=demo/text u_gain=1 u_gain=2]text[/fx]");
    REQUIRE_FALSE(duplicate.diagnostics.empty());
    CHECK(duplicate.diagnostics.front().code == "rich_text.invalid_material_tag");
    CHECK(duplicate.diagnostics.front().message.find("duplicate") != std::string::npos);
}

TEST_CASE("Nested rich text Materials completely shadow outer occurrence attributes")
{
    const auto doc =
        parse_rich_text("[fx=outer u_outer=1]before [fx=inner u_inner=2]inner[/fx] after[/fx]");
    REQUIRE(doc.diagnostics.empty());
    const auto nonempty = [&](std::string_view text) -> const RichTextRun* {
        const auto found = std::find_if(doc.runs.begin(), doc.runs.end(),
                                        [&](const auto& run) { return run.text == text; });
        return found == doc.runs.end() ? nullptr : &*found;
    };
    const auto* before = nonempty("before ");
    const auto* inner = nonempty("inner");
    const auto* after = nonempty(" after");
    REQUIRE(before != nullptr);
    REQUIRE(inner != nullptr);
    REQUIRE(after != nullptr);
    CHECK(before->style.material_id == "outer");
    REQUIRE(before->style.material_attributes.size() == 1u);
    CHECK(before->style.material_attributes[0].name == "u_outer");
    CHECK(inner->style.material_id == "inner");
    REQUIRE(inner->style.material_attributes.size() == 1u);
    CHECK(inner->style.material_attributes[0].name == "u_inner");
    CHECK(after->style.material_id == "outer");
    REQUIRE(after->style.material_attributes.size() == 1u);
    CHECK(after->style.material_attributes[0].name == "u_outer");
}

TEST_CASE("Rich text parser rejects removed tags, malformed operands and unbalanced spans")
{
    for (const std::string_view input : {"[a]x[/a]",
                                         "[bc=#fff]x[/bc]",
                                         "[bs=1]x[/bs]",
                                         "[c=#fff]x[/c]",
                                         "[d]x[/d]",
                                         "[f=body]x[/f]",
                                         "[mat id=m]x[/mat]",
                                         "[o=x]x[/o]",
                                         "[p]",
                                         "[s=38]x[/s]",
                                         "[x=1]x",
                                         "[y=2]x",
                                         "[unknown]x",
                                         "[b]x",
                                         "[b][i]x[/b][/i]",
                                         "[size=3]x[/size]",
                                         "[size=513]x[/size]",
                                         "[color=#ggg]x[/color]",
                                         "[color=#12345]x[/color]",
                                         "[speed *0.09]x[/speed]",
                                         "[speed 1001]x[/speed]",
                                         "[speed 10 extra]x[/speed]",
                                         "[speed *2]text",
                                         "[speed 40]text",
                                         "[pause 0s]",
                                         "[pause 61s]",
                                         "[pause 2]",
                                         "[page 60001ms]",
                                         "[page 1s lock]",
                                         "[obj=a][obj=b]x[/obj][/obj]",
                                         "[nw]x",
                                         "[nw][page]",
                                         "x]",
                                         "[b"}) {
        CAPTURE(input);
        const auto doc = parse_rich_text(input);
        REQUIRE_FALSE(doc.diagnostics.empty());
        CHECK(doc.diagnostics.front().severity == ErrorSeverity::Error);
        CHECK(doc.runs.front().style.object_id.empty());
        CHECK(doc.runs.front().style.material_id.empty());
    }
    CHECK(strip_rich_text_tags("te[[i]]st[[/i]]") == "te[i]st[/i]");
    CHECK(strip_rich_text_tags("[[label|undeclared]]") == "[label|undeclared]");
}

TEST_CASE("Rich text explicit size and RGBA color retain their values")
{
    const auto doc = parse_rich_text("[size=12][color=#00000080]x[/color][/size]");
    REQUIRE(doc.diagnostics.empty());
    REQUIRE(doc.runs.size() == 1);
    CHECK(doc.runs[0].style.explicit_size);
    CHECK(doc.runs[0].style.font_size == 12);
    CHECK(doc.runs[0].style.explicit_color);
    CHECK(doc.runs[0].style.color.a == 128);
}

TEST_CASE("Room description diff marks changed plain text as diff runs")
{
    auto doc = diff_room_description("You see a door.", "You see an open door.");

    REQUIRE(doc.plain_text == "You see an open door.");
    bool found_diff = false;
    for (const auto& run : doc.runs) {
        if (run.style.diff && run.text == "n open") {
            found_diff = true;
        }
    }
    CHECK(found_diff);
}

TEST_CASE("Rich text pagination and timeline split semantic documents without render dependencies")
{
    auto doc = parse_rich_text("[b]abcd[/b][page 0.25s]efgh");
    auto pages = paginate_rich_text(doc, 2);

    REQUIRE(pages.size() == 4);
    CHECK(pages[0].plain_text == "ab");
    CHECK((pages[0].runs[0].style.font_style & FontBold) != 0);
    CHECK(pages[2].plain_text == "ef");

    auto timeline = make_rich_text_timeline(doc, 4);
    REQUIRE(timeline.size() == 3);
    CHECK(timeline[0].type == RichTextTimelineItem::Type::Text);
    CHECK(timeline[1].type == RichTextTimelineItem::Type::PageBreak);
    CHECK(timeline[1].delay_ms == 250);
}

TEST_CASE("Rich text JSON round-trips semantic document data")
{
    auto doc = parse_rich_text(
        "[obj=key-object]Key[/obj] [b][i]bold[/i][/b] [color=#bed]color[/color][page 0.5s][pause "
        "2s lock][speed 75]shake[/speed]");
    REQUIRE_FALSE(doc.runs.empty());
    doc.runs[0].style.material_id = "text/effect";
    doc.runs[0].style.material_attributes = {{"u_gain", "1.5"}};
    doc.runs[0].style.material_overrides = {
        {"u_enabled", RichTextMaterialValue{true}},
        {"u_gain", RichTextMaterialValue{1.5f}},
        {"u_tint", RichTextMaterialValue{RichTextMaterialColor{1.0f, 0.5f, 0.0f, 1.0f}}},
    };

    RichTextDocument copy;
    REQUIRE(decode_rich_text_document(encode_rich_text_document(doc), copy));

    CHECK(copy.source == doc.source);
    CHECK(copy.plain_text == doc.plain_text);
    REQUIRE(copy.runs.size() == doc.runs.size());
    CHECK(copy.runs[0].style.object_id == "key-object");
    CHECK(copy.runs[0].style.material_id == "text/effect");
    CHECK(copy.runs[0].style.material_attributes == doc.runs[0].style.material_attributes);
    CHECK(copy.runs[0].style.material_overrides == doc.runs[0].style.material_overrides);
    CHECK((copy.runs[2].style.font_style & FontBold) != 0);
    CHECK((copy.runs[2].style.font_style & FontItalic) != 0);
    CHECK(copy.runs[4].style.color.r == 0xbb);
    CHECK(std::any_of(copy.runs.begin(), copy.runs.end(), [](const auto& run) {
        return run.beat == RichTextBeat::LockedPause && run.duration_ms == 2000;
    }));
    CHECK(copy.runs.back().absolute_speed);
    CHECK(copy.runs.back().speed == 75.0f);
    REQUIRE(copy.page_breaks.size() == 1);
    CHECK(copy.page_breaks[0].delay_ms == 500);
}

TEST_CASE("Rich text codec keeps its named wire shape and rejects malformed collections")
{
    const auto encoded = encode_rich_text_document(parse_rich_text("[b]hello[/b]"));
    REQUIRE(encoded.is_object());
    CHECK(encoded.at("source") == "[b]hello[/b]");
    CHECK(encoded.at("plain_text") == "hello");
    REQUIRE(encoded.at("runs").is_array());
    REQUIRE(encoded.at("page_breaks").is_array());
    CHECK_FALSE(encoded.at("runs")[0].contains("animation"));
    auto legacy = encoded;
    legacy["runs"][0]["animation"] = jsoncons::json::object();

    RichTextDocument output;
    for (const auto* field : {"style_id", "font_alias", "material_id", "object_id", "font_size",
                              "font_style", "explicit_size", "explicit_color", "outline_thickness",
                              "diff", "material_attributes", "material_overrides", "color"}) {
        auto malformed = encoded;
        malformed["runs"][0]["style"][field] = nullptr;
        INFO(field);
        CHECK_FALSE(decode_rich_text_document(malformed, output));
    }
    CHECK_FALSE(decode_rich_text_document(legacy, output));
    CHECK_FALSE(decode_rich_text_document(jsoncons::json::array(), output));
    CHECK_FALSE(decode_rich_text_document(
        jsoncons::json(jsoncons::json::object({{"runs", "not-an-array"}})), output));
    CHECK_FALSE(
        decode_rich_text_document(jsoncons::json(jsoncons::json::object(
                                      {{"runs", jsoncons::json::array({"not-an-object"})}})),
                                  output));
    CHECK_FALSE(decode_rich_text_document(
        jsoncons::json(jsoncons::json::object({{"page_breaks", "not-an-array"}})), output));
}

TEST_CASE("Rich text codec rejects malformed document, run and page cursor fields atomically")
{
    const auto encoded = encode_rich_text_document(parse_rich_text("A[page 1s]B"));
    RichTextDocument output = parse_rich_text("Unchanged");
    REQUIRE(encoded["page_breaks"].size() == 1);
    for (const auto* key : {"source", "plain_text", "runs", "page_breaks"}) {
        auto malformed = encoded;
        malformed[key] = nullptr;
        CHECK_FALSE(decode_rich_text_document(malformed, output));
        malformed.erase(key);
        CHECK_FALSE(decode_rich_text_document(malformed, output));
    }
    for (const auto* key : {"text", "new_group", "start_on_new_line"}) {
        auto malformed = encoded;
        malformed["runs"][0][key] = nullptr;
        CHECK_FALSE(decode_rich_text_document(malformed, output));
        malformed["runs"][0].erase(key);
        CHECK_FALSE(decode_rich_text_document(malformed, output));
    }
    for (const auto* key : {"run_index", "delay_ms"}) {
        auto malformed = encoded;
        malformed["page_breaks"][0][key] = "invalid";
        CHECK_FALSE(decode_rich_text_document(malformed, output));
        malformed["page_breaks"][0].erase(key);
        CHECK_FALSE(decode_rich_text_document(malformed, output));
    }
    auto malformed = encoded;
    malformed["page_breaks"][0]["run_index"] = 999;
    CHECK_FALSE(decode_rich_text_document(malformed, output));
    malformed = encoded;
    malformed["page_breaks"][0]["delay_ms"] = 60001;
    CHECK_FALSE(decode_rich_text_document(malformed, output));
    CHECK(output.plain_text == "Unchanged");
    REQUIRE(decode_rich_text_document(encoded, output));
    CHECK(output.plain_text == "AB");
}
