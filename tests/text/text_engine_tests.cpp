#include <noveltea/text/text_asset_loader.hpp>
#include <noveltea/jobs/job_executor.hpp>
#include "text/text_engine.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <graphemebreak.h>
#include <linebreak.h>
#include <wordbreak.h>

#include <algorithm>
#include <array>
#include <optional>
#include <string>

using namespace noveltea;

namespace {

assets::AssetManager make_assets()
{
    assets::AssetManager assets;
    assets.mount_directory("project", std::string(NOVELTEA_SOURCE_DIR) + "/apps/sandbox/assets");
    assets.mount_directory("system", std::string(NOVELTEA_SOURCE_DIR) + "/engine/assets/system");
    return assets;
}

std::optional<char> marker_at_boundary(const std::vector<char>& markers, const std::string& value,
                                       size_t offset)
{
    const auto index = noveltea::text::unibreak_marker_index_for_boundary(value, offset);
    if (!index) {
        return std::nullopt;
    }
    REQUIRE(*index < markers.size());
    return markers[*index];
}

Text make_text(FontHandle font, std::string value, float size = 24.0f)
{
    Text text;
    text.font = font;
    text.value = std::move(value);
    text.bounds = {0.0f, 0.0f, 500.0f, 0.0f};
    text.style.size = size;
    text.language = "en";
    return text;
}

FontFamilyHandle register_liberation_regular(noveltea::text::TextEngine& engine,
                                             std::string alias = std::string(kSystemFontAlias),
                                             bool synthetic_styles = true)
{
    FontFamilyDesc family;
    family.alias = std::move(alias);
    family.regular = FontDesc{std::string(kSystemFontAsset)};
    family.synthetic_styles = synthetic_styles;
    return engine.register_font_family(family);
}

std::vector<PositionedGlyph> glyphs_for(const TextLayout& layout)
{
    std::vector<PositionedGlyph> glyphs;
    for (const auto& line : layout.lines) {
        for (const auto& run : line.visual_runs) {
            glyphs.insert(glyphs.end(), run.glyphs.begin(), run.glyphs.end());
        }
    }
    return glyphs;
}

// A test-only GSUB table with two explicit single substitutions. The bundled faces do
// not declare smcp or tnum. Replacing GSUB in a private in-memory face lets the test
// distinguish actual feature forwarding from HarfBuzz's unsupported-feature no-op.
std::vector<uint8_t> font_with_feature_witness(std::vector<uint8_t> bytes, uint16_t lower,
                                               uint16_t small_cap, uint16_t proportional,
                                               uint16_t tabular)
{
    const auto read16 = [&](size_t i) {
        return static_cast<uint16_t>((uint16_t{bytes.at(i)} << 8u) | bytes.at(i + 1));
    };
    const auto write32 = [&](size_t i, uint32_t value) {
        for (size_t j = 0; j < 4; ++j)
            bytes.at(i + j) = static_cast<uint8_t>(value >> (24u - j * 8u));
    };
    const auto high = [](uint16_t value) { return static_cast<uint8_t>(value >> 8u); };
    const auto low = [](uint16_t value) { return static_cast<uint8_t>(value); };
    const std::vector<uint8_t> gsub{
        // Header: ScriptList at 10, FeatureList at 32, LookupList at 58.
        0,
        1,
        0,
        0,
        0,
        10,
        0,
        32,
        0,
        58,
        // DFLT script, default language, no required feature, optional features 0 and 1.
        0,
        1,
        'D',
        'F',
        'L',
        'T',
        0,
        8,
        0,
        4,
        0,
        0,
        0,
        0,
        255,
        255,
        0,
        2,
        0,
        0,
        0,
        1,
        // smcp and tnum feature records, each with one lookup.
        0,
        2,
        's',
        'm',
        'c',
        'p',
        0,
        14,
        't',
        'n',
        'u',
        'm',
        0,
        20,
        0,
        0,
        0,
        1,
        0,
        0,
        0,
        0,
        0,
        1,
        0,
        1,
        // Two lookup type 1 (SingleSubst) tables.
        0,
        2,
        0,
        6,
        0,
        28,
        0,
        1,
        0,
        0,
        0,
        1,
        0,
        8,
        0,
        2,
        0,
        8,
        0,
        1,
        high(small_cap),
        low(small_cap),
        0,
        1,
        0,
        1,
        high(lower),
        low(lower),
        0,
        1,
        0,
        0,
        0,
        1,
        0,
        8,
        0,
        2,
        0,
        8,
        0,
        1,
        high(tabular),
        low(tabular),
        0,
        1,
        0,
        1,
        high(proportional),
        low(proportional),
    };
    REQUIRE(gsub.size() == 108);
    size_t record = 0;
    for (size_t i = 0; i < read16(4); ++i) {
        const auto offset = 12 + 16 * i;
        if (bytes.at(offset) == 'G' && bytes.at(offset + 1) == 'S' && bytes.at(offset + 2) == 'U' &&
            bytes.at(offset + 3) == 'B') {
            record = offset;
            break;
        }
    }
    REQUIRE(record != 0);
    while (bytes.size() % 4 != 0)
        bytes.push_back(0);
    uint32_t checksum = 0;
    for (size_t i = 0; i < gsub.size(); i += 4) {
        checksum += (uint32_t{gsub[i]} << 24u) | (uint32_t{gsub[i + 1]} << 16u) |
                    (uint32_t{gsub[i + 2]} << 8u) | gsub[i + 3];
    }
    write32(record + 4, checksum);
    write32(record + 8, static_cast<uint32_t>(bytes.size()));
    write32(record + 12, static_cast<uint32_t>(gsub.size()));
    bytes.insert(bytes.end(), gsub.begin(), gsub.end());
    return bytes;
}

class ImmediateJobContext final : public noveltea::jobs::JobContext {
public:
    [[nodiscard]] bool cancellation_requested() const noexcept override { return false; }
    [[nodiscard]] bool cooperative_budget_expired() const noexcept override { return false; }
    void report_progress(noveltea::jobs::JobProgress) noexcept override {}
};

noveltea::assets::FontAsset prepare_font(noveltea::text::TextFontAssetLoader& loader,
                                         const noveltea::assets::FontAssetRequest& request)
{
    auto task = loader.create_font_preparation_task(request);
    REQUIRE(task != nullptr);
    ImmediateJobContext context;
    while (true) {
        const auto outcome = task->step(context);
        REQUIRE(outcome.status != noveltea::jobs::JobStepStatus::Failed);
        if (outcome.status == noveltea::jobs::JobStepStatus::Completed)
            break;
    }
    auto finalized = task->finalize_on_owner();
    REQUIRE(finalized);
    return std::move(finalized.value().asset);
}

} // namespace

TEST_CASE("TextFontAssetLoader resolves system and compatibility aliases")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    noveltea::text::TextFontAssetLoader loader(assets, engine);
    assets.bind_font_loader(&loader);

    auto regular = prepare_font(loader, noveltea::assets::FontAssetRequest{});
    CHECK(regular.face);
    CHECK(regular.resolved_alias == std::string(kSystemFontAlias));

    auto bold = prepare_font(loader, noveltea::assets::FontAssetRequest{.alias = "Liberation Sans",
                                                                        .source_path = std::nullopt,
                                                                        .style = TextFontBold});
    CHECK(bold.face);
    CHECK(bold.resolved_alias == std::string(kSystemFontAlias));
    CHECK(bold.requested_style == TextFontBold);
    CHECK((bold.synthetic_style & TextFontBold) != 0u);
}

TEST_CASE("Releasing a prepared system font leaves the permanent Stage Text fallback usable",
          "[text][font-residency]")
{
    using namespace noveltea::text;
    auto assets = make_assets();
    TextEngine engine(assets);
    const auto system = register_liberation_regular(engine);
    REQUIRE(system);
    const auto permanent = engine.resolve_font(system, TextFontRegular).face;
    REQUIRE(permanent);
    TextFontAssetLoader loader(assets, engine);
    assets.bind_font_loader(&loader);

    // Exercise the real prepared-font lifetime used by RuntimeUI and
    // structured prefetch, not just direct font family registration.
    const auto prepare_system = [&]() {
        auto task = loader.create_font_preparation_task(assets::FontAssetRequest{
            .alias = std::string(kSystemFontAlias), .source_path = std::nullopt});
        REQUIRE(task != nullptr);
        ImmediateJobContext context;
        while (true) {
            const auto outcome = task->step(context);
            REQUIRE(outcome.status != jobs::JobStepStatus::Failed);
            if (outcome.status == jobs::JobStepStatus::Completed)
                break;
        }
        auto result = task->finalize_on_owner();
        REQUIRE(result);
        return std::move(result).value();
    };
    auto first = prepare_system();
    auto second = prepare_system();
    CHECK(first.asset.face != permanent);
    CHECK(second.asset.face != permanent);
    CHECK(engine.resolve_font(kSystemFontAlias, TextFontRegular).face == permanent);
    first.destroy_on_owner(first.asset);
    second.destroy_on_owner(second.asset);
    CHECK(engine.default_font_family() == system);
    CHECK(engine.resolve_font(kSystemFontAlias, TextFontRegular).face == permanent);
    CHECK(engine.resolve_font(kSystemFontDisplayName, TextFontRegular).face == permanent);

    StyledText text;
    text.value = "Text hello bold";
    text.bounds = {0.0f, 0.0f, 264.0f, 95.0f};
    text.spans.push_back({.source_byte_begin = 0,
                          .source_byte_end = 11,
                          .font_alias = std::string(kSystemFontAlias),
                          .size = 24.0f});
    text.spans.push_back({.source_byte_begin = 11,
                          .source_byte_end = 15,
                          .font_alias = std::string(kSystemFontAlias),
                          .font_style = TextFontBold,
                          .size = 24.0f});
    const auto glyphs = glyphs_for(engine.layout_text(text));
    REQUIRE_FALSE(glyphs.empty());
    for (const auto& glyph : glyphs) {
        CHECK(glyph.font == permanent);
        CHECK(glyph.glyph_id != 0);
    }
}

TEST_CASE("TextEngine resolves regular-only font families with synthetic style fallback")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto system_family = register_liberation_regular(engine);
    REQUIRE(system_family);
    const auto family = register_liberation_regular(engine, "body");
    REQUIRE(family);
    engine.set_default_font_family(family);

    const auto system_by_name = engine.resolve_font(kSystemFontDisplayName, TextFontRegular);
    CHECK(system_by_name.face);

    const auto regular = engine.resolve_font("body", TextFontRegular);
    const auto bold = engine.resolve_font("body", TextFontBold);
    const auto italic = engine.resolve_font("body", TextFontItalic);
    const auto bold_italic = engine.resolve_font("body", TextFontBold | TextFontItalic);

    REQUIRE(regular.face);
    CHECK(bold.face == regular.face);
    CHECK(italic.face == regular.face);
    CHECK(bold_italic.face == regular.face);
    CHECK(bold.synthetic_style == TextFontBold);
    CHECK(italic.synthetic_style == TextFontItalic);
    CHECK(bold_italic.synthetic_style == (TextFontBold | TextFontItalic));

    const auto missing = engine.resolve_font("missing-family", TextFontBold);
    CHECK(missing.face == regular.face);
    CHECK(missing.synthetic_style == TextFontBold);
}

TEST_CASE("StyledText preserves synthetic font style on positioned glyphs")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto family = register_liberation_regular(engine, "body");
    REQUIRE(family);
    engine.set_default_font_family(family);

    StyledText text;
    text.value = "Bold plain";
    text.bounds = {0.0f, 0.0f, 500.0f, 0.0f};
    text.language = "en";
    text.spans.push_back(TextSpan{.source_byte_begin = 0,
                                  .source_byte_end = 4,
                                  .font_alias = "body",
                                  .font_style = TextFontBold,
                                  .size = 24.0f});
    text.spans.push_back(TextSpan{.source_byte_begin = 4,
                                  .source_byte_end = static_cast<uint32_t>(text.value.size()),
                                  .font_alias = "body",
                                  .font_style = TextFontRegular,
                                  .size = 24.0f});

    const auto layout = engine.layout_text(text);
    const auto glyphs = glyphs_for(layout);
    REQUIRE_FALSE(glyphs.empty());
    CHECK(glyphs.front().synthetic_font_style == TextFontBold);
    CHECK(std::ranges::any_of(glyphs, [](const PositionedGlyph& glyph) {
        return glyph.source_byte_begin >= 4 && glyph.synthetic_font_style == TextFontRegular;
    }));
}

TEST_CASE("StyledText resolves missing shaped clusters through ordered fallback families")
{
    auto assets = make_assets();
    assets.mount_directory("fixtures", std::string(NOVELTEA_SOURCE_DIR) + "/tests/assets/fonts");
    noveltea::text::TextEngine engine(assets);

    FontFamilyDesc body;
    body.alias = "body";
    body.regular = FontDesc{"fixtures:/FallbackPrimary.bdf"};
    const auto body_family = engine.register_font_family(body);
    REQUIRE(body_family);
    const auto body_face = engine.resolve_font(body_family, TextFontRegular).face;
    REQUIRE(body_face);

    FontFamilyDesc emoji;
    emoji.alias = "emoji";
    emoji.regular = FontDesc{"fixtures:/FallbackSymbols.bdf"};
    const auto emoji_family = engine.register_font_family(emoji);
    REQUIRE(emoji_family);
    const auto emoji_face = engine.resolve_font(emoji_family, TextFontRegular).face;
    REQUIRE(emoji_face);

    StyledText text;
    text.value = "A\xE2\x98\xBA";
    text.bounds = {0.0f, 0.0f, 500.0f, 0.0f};
    text.language = "en";
    text.fallback_font_aliases = {"emoji"};
    text.spans.push_back(TextSpan{.source_byte_begin = 0,
                                  .source_byte_end = static_cast<uint32_t>(text.value.size()),
                                  .font_alias = "body",
                                  .size = 8.0f});

    const auto glyphs = glyphs_for(engine.layout_text(text));
    REQUIRE_FALSE(glyphs.empty());
    CHECK(std::ranges::any_of(glyphs, [&](const PositionedGlyph& glyph) {
        return glyph.source_byte_begin == 0 && glyph.font == body_face;
    }));
    CHECK(std::ranges::any_of(glyphs, [&](const PositionedGlyph& glyph) {
        return glyph.source_byte_begin == 1 && glyph.font == emoji_face && glyph.glyph_id != 0;
    }));
    CHECK(engine.unresolved_clusters(text).empty());
}

TEST_CASE("TextEngine coverage diagnostics report unresolved shaped clusters")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto body = register_liberation_regular(engine, "body");
    REQUIRE(body);
    engine.set_default_font_family(body);

    StyledText text;
    text.value = "ok \xF4\x8F\xBF\xBF";
    text.bounds = {0.0f, 0.0f, 500.0f, 0.0f};
    text.language = "en";
    text.spans.push_back(TextSpan{.source_byte_begin = 0,
                                  .source_byte_end = static_cast<uint32_t>(text.value.size()),
                                  .font_alias = "body",
                                  .size = 24.0f});

    const auto gaps = engine.unresolved_clusters(text);
    REQUIRE(gaps.size() == 1);
    CHECK(gaps.front().source_byte_begin == 3);
    CHECK(gaps.front().source_byte_end == 7);
    CHECK(gaps.front().text == "\xF4\x8F\xBF\xBF");
}

TEST_CASE("TextEngine coverage diagnostics retain locale Message and effective stack attribution")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto body = register_liberation_regular(engine, "body");
    REQUIRE(body);
    engine.set_default_font_family(body);

    StyledText text;
    text.value = "missing \xF4\x8F\xBF\xBF";
    text.bounds = {0.0f, 0.0f, 500.0f, 0.0f};
    text.language = "ja";
    text.fallback_font_aliases = {"jp", "symbols"};
    text.spans.push_back(TextSpan{.source_byte_begin = 0,
                                  .source_byte_end = static_cast<uint32_t>(text.value.size()),
                                  .font_alias = "body",
                                  .size = 24.0f});

    noveltea::text::TextCoverageContext context{
        .locale = "ja",
        .message_id = "msg-dialogue-1",
        .source_path = "/localization/translations/ja/msg-dialogue-1",
        .effective_font_stack = {"jp", "symbols", "system"}};
    const auto diagnostics = engine.coverage_diagnostics(text, context);
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics.front().gap.text == "\xF4\x8F\xBF\xBF");
    CHECK(diagnostics.front().context.locale == "ja");
    CHECK(diagnostics.front().context.message_id == "msg-dialogue-1");
    CHECK(diagnostics.front().context.source_path ==
          "/localization/translations/ja/msg-dialogue-1");
    CHECK(diagnostics.front().context.effective_font_stack ==
          std::vector<std::string>{"jp", "symbols", "system"});
}

TEST_CASE("StyledText mixed sizes affect real advances line height and wrapping")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto family = register_liberation_regular(engine, "body");
    REQUIRE(family);
    engine.set_default_font_family(family);

    StyledText mixed;
    mixed.value = "Big small wrap";
    mixed.bounds = {0.0f, 0.0f, 140.0f, 0.0f};
    mixed.language = "en";
    mixed.spans.push_back(TextSpan{
        .source_byte_begin = 0, .source_byte_end = 3, .font_alias = "body", .size = 48.0f});
    mixed.spans.push_back(TextSpan{.source_byte_begin = 3,
                                   .source_byte_end = static_cast<uint32_t>(mixed.value.size()),
                                   .font_alias = "body",
                                   .size = 16.0f});

    StyledText small = mixed;
    small.spans.front().size = 16.0f;

    const auto mixed_layout = engine.layout_text(mixed);
    const auto small_layout = engine.layout_text(small);
    const auto mixed_glyphs = glyphs_for(mixed_layout);
    const auto small_glyphs = glyphs_for(small_layout);
    REQUIRE_FALSE(mixed_glyphs.empty());
    REQUIRE_FALSE(small_glyphs.empty());
    CHECK(mixed_glyphs.front().logical_pixel_size == 48.0f);
    CHECK(mixed_glyphs.front().advance.x > small_glyphs.front().advance.x);
    CHECK(mixed_layout.metrics.line_height > small_layout.metrics.line_height);
    CHECK(mixed_layout.metrics.line_count >= small_layout.metrics.line_count);
}

TEST_CASE("StyledText fills span gaps without losing source byte ranges")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto family = register_liberation_regular(engine, "body");
    REQUIRE(family);
    engine.set_default_font_family(family);

    StyledText text;
    text.value = "abc def";
    text.bounds = {0.0f, 0.0f, 500.0f, 0.0f};
    text.language = "en";
    text.spans.push_back(TextSpan{.source_byte_begin = 0,
                                  .source_byte_end = 3,
                                  .font_alias = "body",
                                  .font_style = TextFontBold,
                                  .size = 24.0f});
    text.spans.push_back(TextSpan{.source_byte_begin = 4,
                                  .source_byte_end = static_cast<uint32_t>(text.value.size()),
                                  .font_alias = "body",
                                  .font_style = TextFontItalic,
                                  .size = 24.0f});

    const auto layout = engine.layout_text(text);
    const auto glyphs = glyphs_for(layout);
    REQUIRE_FALSE(glyphs.empty());
    CHECK(std::ranges::any_of(glyphs, [](const PositionedGlyph& glyph) {
        return glyph.source_byte_begin == 3 && glyph.synthetic_font_style == TextFontRegular;
    }));
    CHECK(std::ranges::any_of(glyphs, [](const PositionedGlyph& glyph) {
        return glyph.source_byte_begin >= 4 && (glyph.synthetic_font_style & TextFontItalic) != 0;
    }));
}

TEST_CASE("StyledText normalizes overlapping span ranges")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto family = register_liberation_regular(engine, "body");
    REQUIRE(family);
    engine.set_default_font_family(family);

    StyledText text;
    text.value = "abcdef xyz";
    text.bounds = {0.0f, 0.0f, 500.0f, 0.0f};
    text.language = "en";
    text.spans.push_back(TextSpan{.source_byte_begin = 0,
                                  .source_byte_end = 6,
                                  .font_alias = "body",
                                  .font_style = TextFontBold,
                                  .size = 24.0f});
    text.spans.push_back(TextSpan{.source_byte_begin = 3,
                                  .source_byte_end = 10,
                                  .font_alias = "body",
                                  .font_style = TextFontItalic,
                                  .size = 24.0f});

    const auto layout = engine.layout_text(text);
    const auto glyphs = glyphs_for(layout);
    REQUIRE_FALSE(glyphs.empty());
    CHECK(std::ranges::all_of(glyphs, [&](const PositionedGlyph& glyph) {
        return glyph.source_byte_begin < glyph.source_byte_end &&
               glyph.source_byte_end <= text.value.size();
    }));
    CHECK(std::ranges::all_of(glyphs, [](const PositionedGlyph& glyph) {
        return glyph.source_byte_begin < 6 ? (glyph.synthetic_font_style & TextFontBold) != 0
                                           : (glyph.synthetic_font_style & TextFontItalic) != 0;
    }));
}

TEST_CASE("StyledText preserves bidi smoke ordering across style boundaries")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto family = register_liberation_regular(engine, "body");
    REQUIRE(family);
    engine.set_default_font_family(family);

    StyledText text;
    text.value = std::string("abc ") + "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D" + " def";
    text.bounds = {0.0f, 0.0f, 500.0f, 0.0f};
    text.language = "he";
    text.spans.push_back(TextSpan{.source_byte_begin = 0,
                                  .source_byte_end = 4,
                                  .font_alias = "body",
                                  .font_style = TextFontBold,
                                  .size = 24.0f});
    text.spans.push_back(TextSpan{.source_byte_begin = 4,
                                  .source_byte_end = 12,
                                  .font_alias = "body",
                                  .font_style = TextFontItalic,
                                  .size = 24.0f});
    text.spans.push_back(TextSpan{.source_byte_begin = 12,
                                  .source_byte_end = static_cast<uint32_t>(text.value.size()),
                                  .font_alias = "body",
                                  .font_style = TextFontRegular,
                                  .size = 24.0f});

    const auto layout = engine.layout_text(text);
    REQUIRE(layout.lines.size() == 1);
    CHECK(layout.lines.front().visual_runs.size() >= 3);
    CHECK(std::ranges::any_of(layout.lines.front().visual_runs, [](const ShapedRun& run) {
        return run.direction == TextDirection::RightToLeft;
    }));
    const auto glyphs = glyphs_for(layout);
    REQUIRE_FALSE(glyphs.empty());
    CHECK(std::ranges::any_of(glyphs, [](const PositionedGlyph& glyph) {
        return glyph.source_byte_begin >= 4 && glyph.source_byte_begin < 12 &&
               (glyph.synthetic_font_style & TextFontItalic) != 0;
    }));
}

TEST_CASE("StyledText snaps invalid UTF-8 span boundaries")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto family = register_liberation_regular(engine, "body");
    REQUIRE(family);
    engine.set_default_font_family(family);

    StyledText text;
    text.value = "caf\xC3\xA9 xyz";
    text.bounds = {0.0f, 0.0f, 500.0f, 0.0f};
    text.language = "en";
    text.spans.push_back(TextSpan{.source_byte_begin = 0,
                                  .source_byte_end = 4,
                                  .font_alias = "body",
                                  .font_style = TextFontBold,
                                  .size = 24.0f});
    text.spans.push_back(TextSpan{.source_byte_begin = 4,
                                  .source_byte_end = static_cast<uint32_t>(text.value.size()),
                                  .font_alias = "body",
                                  .font_style = TextFontItalic,
                                  .size = 24.0f});

    const auto layout = engine.layout_text(text);
    const auto glyphs = glyphs_for(layout);
    REQUIRE_FALSE(glyphs.empty());
    const auto e_acute =
        std::find_if(glyphs.begin(), glyphs.end(),
                     [](const PositionedGlyph& glyph) { return glyph.source_byte_begin == 3; });
    REQUIRE(e_acute != glyphs.end());
    CHECK(e_acute->source_byte_end == 5);
    CHECK((e_acute->synthetic_font_style & TextFontBold) != 0);
}

TEST_CASE("TextEngine synthetic raster style has a distinct cache key and bitmap")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);
    const uint32_t glyph_id = engine.glyph_index(font, 'A');
    REQUIRE(glyph_id != 0);

    const auto regular = engine.rasterize_glyph(font, glyph_id, 24.0f, TextFontRegular);
    const auto bold = engine.rasterize_glyph(font, glyph_id, 24.0f, TextFontBold);
    const auto italic = engine.rasterize_glyph(font, glyph_id, 24.0f, TextFontItalic);
    const auto combined =
        engine.rasterize_glyph(font, glyph_id, 24.0f, TextFontBold | TextFontItalic);
    REQUIRE(regular);
    REQUIRE(bold);
    REQUIRE(italic);
    REQUIRE(combined);
    CHECK_FALSE(regular->coverage.empty());
    CHECK_FALSE(bold->coverage.empty());
    CHECK(regular->coverage != bold->coverage);
    CHECK(regular->coverage != italic->coverage);
    CHECK(bold->coverage != combined->coverage);
    CHECK(italic->coverage != combined->coverage);
    const auto repeated = engine.rasterize_glyph(font, glyph_id, 24.0f, TextFontRegular);
    REQUIRE(repeated);
    CHECK(repeated->coverage == regular->coverage);
}

TEST_CASE("Real style faces take precedence over synthetic glyph rasterization")
{
    auto assets = make_assets();
    assets.mount_directory("lab", std::string(NOVELTEA_SOURCE_DIR) +
                                      "/tests/projects/feature-lab/assets/fonts");
    noveltea::text::TextEngine engine(assets);
    FontFamilyDesc family;
    family.alias = "real-faces";
    family.regular = FontDesc{"lab:/DejaVuSans.ttf"};
    family.bold = FontDesc{"lab:/DejaVuSans-Bold.ttf"};
    family.italic = FontDesc{"lab:/DejaVuSans-Oblique.ttf"};
    REQUIRE(engine.register_font_family(family));
    const auto regular = engine.resolve_font(family.alias, TextFontRegular);
    const auto bold = engine.resolve_font(family.alias, TextFontBold);
    const auto italic = engine.resolve_font(family.alias, TextFontItalic);
    const auto combined = engine.resolve_font(family.alias, TextFontBold | TextFontItalic);
    REQUIRE(regular.face);
    REQUIRE(bold.face);
    REQUIRE(italic.face);
    CHECK(regular.face != bold.face);
    CHECK(regular.face != italic.face);
    CHECK(bold.face != italic.face);
    CHECK(bold.synthetic_style == TextFontRegular);
    CHECK(italic.synthetic_style == TextFontRegular);
    CHECK(combined.face == italic.face);
    CHECK(combined.synthetic_style == TextFontBold);

    StyledText styled;
    styled.value = "AAAA";
    styled.bounds = {0, 0, 500, 0};
    const std::array<uint32_t, 4> styles{TextFontRegular, TextFontBold, TextFontItalic,
                                         TextFontBold | TextFontItalic};
    const std::array<ResolvedFont, 4> resolved{regular, bold, italic, combined};
    for (uint32_t i = 0; i < styles.size(); ++i) {
        TextSpan span;
        span.source_byte_begin = i;
        span.source_byte_end = i + 1;
        span.font_alias = family.alias;
        span.font_style = styles[i];
        styled.spans.push_back(span);
    }
    const auto glyphs = glyphs_for(engine.layout_text(styled));
    REQUIRE(glyphs.size() == styles.size());
    for (size_t i = 0; i < glyphs.size(); ++i) {
        CHECK(glyphs[i].font == resolved[i].face);
        CHECK(glyphs[i].synthetic_font_style == resolved[i].synthetic_style);
        const auto bitmap =
            engine.rasterize_glyph(glyphs[i].font, glyphs[i].glyph_id, glyphs[i].raster_pixel_size,
                                   glyphs[i].synthetic_font_style);
        REQUIRE(bitmap);
        CHECK_FALSE(bitmap->coverage.empty());
    }
}

TEST_CASE("TextEngine preserves UTF-8 byte clusters for multibyte input")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);

    auto layout = engine.layout_text(make_text(font, "caf\xC3\xA9"));
    const auto glyphs = glyphs_for(layout);
    REQUIRE_FALSE(glyphs.empty());
    CHECK(std::ranges::any_of(glyphs, [](const PositionedGlyph& glyph) {
        return glyph.source_byte_begin == 3 && glyph.source_byte_end == 5;
    }));
}

TEST_CASE("TextEngine keeps logical text metrics stable while raster size follows scale")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);

    Text text = make_text(font, "Scale aware text", 24.0f);
    const auto layout_1 = engine.layout_text(text, 1.0f);
    const auto layout_125 = engine.layout_text(text, 1.25f);
    const auto layout_2 = engine.layout_text(text, 2.0f);
    const auto glyphs_1 = glyphs_for(layout_1);
    const auto glyphs_125 = glyphs_for(layout_125);
    const auto glyphs_2 = glyphs_for(layout_2);
    REQUIRE_FALSE(glyphs_1.empty());
    REQUIRE_FALSE(glyphs_125.empty());
    REQUIRE_FALSE(glyphs_2.empty());

    CHECK(glyphs_1.front().logical_pixel_size == 24.0f);
    CHECK(glyphs_1.front().raster_pixel_size == 24.0f);
    CHECK(glyphs_125.front().raster_pixel_size == 30.0f);
    CHECK(glyphs_2.front().raster_pixel_size == 48.0f);
    CHECK(noveltea::text::glyph_cache_pixel_size_key(glyphs_1.front().raster_pixel_size) !=
          noveltea::text::glyph_cache_pixel_size_key(glyphs_125.front().raster_pixel_size));
    CHECK(layout_125.metrics.width == Catch::Approx(layout_1.metrics.width).margin(1.0f));
    CHECK(layout_2.metrics.width == Catch::Approx(layout_1.metrics.width).margin(1.0f));
}

TEST_CASE("Combining marks and emoji ZWJ sequences are not corrupted by boundary handling")
{
    init_graphemebreak();

    const std::string combining = "e\xCC\x81";
    std::vector<char> combining_breaks(combining.size(), GRAPHEMEBREAK_NOBREAK);
    set_graphemebreaks_utf8(reinterpret_cast<const utf8_t*>(combining.data()), combining.size(),
                            "en", combining_breaks.data());
    CHECK(combining_breaks[1] != GRAPHEMEBREAK_BREAK);

    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);
    const std::string zwj = "\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB";
    Text text = make_text(font, zwj, 24.0f);
    text.bounds.width = 1.0f;
    auto layout = engine.layout_text(text);
    CHECK(layout.metrics.line_count == 1);
}

TEST_CASE("libunibreak UTF-8 boundary conversion uses previous byte marker")
{
    init_linebreak();
    init_graphemebreak();
    init_wordbreak();

    const std::string ascii = "one two";
    std::vector<char> ascii_line(ascii.size(), LINEBREAK_NOBREAK);
    std::vector<char> ascii_word(ascii.size(), WORDBREAK_NOBREAK);
    set_linebreaks_utf8(reinterpret_cast<const utf8_t*>(ascii.data()), ascii.size(), "en",
                        ascii_line.data());
    set_wordbreaks_utf8(reinterpret_cast<const utf8_t*>(ascii.data()), ascii.size(), "en",
                        ascii_word.data());
    REQUIRE(noveltea::text::unibreak_marker_index_for_boundary(ascii, 4) == 3u);
    CHECK(marker_at_boundary(ascii_line, ascii, 4) == LINEBREAK_ALLOWBREAK);
    CHECK(marker_at_boundary(ascii_word, ascii, 3) == WORDBREAK_BREAK);

    const std::string nbsp = "a\xC2\xA0"
                             "b";
    std::vector<char> nbsp_line(nbsp.size(), LINEBREAK_NOBREAK);
    set_linebreaks_utf8(reinterpret_cast<const utf8_t*>(nbsp.data()), nbsp.size(), "en",
                        nbsp_line.data());
    REQUIRE(noveltea::text::unibreak_marker_index_for_boundary(nbsp, 3) == 2u);
    CHECK(marker_at_boundary(nbsp_line, nbsp, 3) != LINEBREAK_ALLOWBREAK);
    CHECK_FALSE(noveltea::text::unibreak_marker_index_for_boundary(nbsp, 2).has_value());

    const std::string combining = "e\xCC\x81";
    std::vector<char> combining_grapheme(combining.size(), GRAPHEMEBREAK_NOBREAK);
    set_graphemebreaks_utf8(reinterpret_cast<const utf8_t*>(combining.data()), combining.size(),
                            "en", combining_grapheme.data());
    CHECK(marker_at_boundary(combining_grapheme, combining, 1) != GRAPHEMEBREAK_BREAK);
    CHECK_FALSE(noveltea::text::unibreak_marker_index_for_boundary(combining, 2).has_value());

    const std::string family = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F"
                               "\x91\xA7\xE2\x80\x8D\xF0\x9F\x91\xA6";
    std::vector<char> family_grapheme(family.size(), GRAPHEMEBREAK_NOBREAK);
    set_graphemebreaks_utf8(reinterpret_cast<const utf8_t*>(family.data()), family.size(), "en",
                            family_grapheme.data());
    for (size_t offset : {4u, 7u, 11u, 14u, 18u, 21u}) {
        CHECK(marker_at_boundary(family_grapheme, family, offset) != GRAPHEMEBREAK_BREAK);
    }

    const std::string cjk = "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E";
    std::vector<char> cjk_line(cjk.size(), LINEBREAK_NOBREAK);
    set_linebreaks_utf8(reinterpret_cast<const utf8_t*>(cjk.data()), cjk.size(), "ja",
                        cjk_line.data());
    REQUIRE(noveltea::text::unibreak_marker_index_for_boundary(cjk, 3) == 2u);
    CHECK(marker_at_boundary(cjk_line, cjk, 3) == LINEBREAK_ALLOWBREAK);
    CHECK_FALSE(noveltea::text::unibreak_marker_index_for_boundary(cjk, 1).has_value());

    const std::string mixed = "\xC3\xA9 xyz";
    std::vector<char> mixed_line(mixed.size(), LINEBREAK_NOBREAK);
    set_linebreaks_utf8(reinterpret_cast<const utf8_t*>(mixed.data()), mixed.size(), "en",
                        mixed_line.data());
    REQUIRE(noveltea::text::unibreak_marker_index_for_boundary(mixed, 3) == 2u);
    CHECK(marker_at_boundary(mixed_line, mixed, 3) == LINEBREAK_ALLOWBREAK);
}

TEST_CASE("HarfBuzz shapes Latin kerning and Arabic without byte reversal")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);

    const auto av = engine.measure_text(make_text(font, "AV")).width;
    const auto a_plus_v = engine.measure_text(make_text(font, "A")).width +
                          engine.measure_text(make_text(font, "V")).width;
    CHECK(av < a_plus_v);

    Text arabic = make_text(font, "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85");
    arabic.direction = TextDirection::RightToLeft;
    arabic.language = "ar";
    auto layout = engine.layout_text(arabic);
    REQUIRE(layout.metrics.line_count == 1);
    REQUIRE_FALSE(layout.lines.front().visual_runs.empty());
    CHECK(layout.lines.front().visual_runs.front().direction == TextDirection::RightToLeft);
    CHECK_FALSE(layout.lines.front().visual_runs.front().glyphs.empty());
}

TEST_CASE("Mixed LTR and RTL text emits visual bidi runs")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);

    auto layout = engine.layout_text(make_text(font, "abc \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D def"));
    REQUIRE(layout.metrics.line_count == 1);
    CHECK(layout.lines.front().visual_runs.size() >= 3);
}

TEST_CASE("Typography OpenType features and tracking affect HarfBuzz shaping")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto font = engine.load_font(FontDesc{std::string(kSystemFontAsset)});
    REQUIRE(font);
    auto text = make_text(font, "AV");
    const auto kerned = engine.measure_text(text).width;
    text.style.open_type_features = {{"kern", 0}};
    const auto unkerned = engine.measure_text(text).width;
    CHECK(unkerned > kerned);
    text.style.letter_spacing = 3.0f;
    CHECK(engine.measure_text(text).width == Catch::Approx(unkerned + 6.0f));
    text.value = "A\nV";
    text.style.line_height = 1.5f;
    const auto layout = engine.layout_text(text);
    CHECK(layout.metrics.line_count == 2);
    CHECK(layout.metrics.line_height == Catch::Approx(36.0f));
    CHECK(layout.metrics.height == Catch::Approx(72.0f));
}

TEST_CASE("Bundled demo font does not claim Hebrew visual coverage")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);

    CHECK(engine.glyph_index(font, 0x05E9) == 0);
    CHECK(engine.glyph_index(font, 0x05DC) == 0);
    CHECK(engine.glyph_index(font, 0x05D5) == 0);
    CHECK(engine.glyph_index(font, 0x05DD) == 0);
}

TEST_CASE("Explicit newlines and height constraints produce deterministic line metrics")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);

    auto layout = engine.layout_text(make_text(font, "one\ntwo\nthree"));
    CHECK(layout.metrics.line_count == 3);
    CHECK(layout.lines[0].source_byte_end == 3);
    CHECK(layout.lines[1].source_byte_begin == 4);

    Text constrained = make_text(font, "one two three four five six seven", 20.0f);
    constrained.bounds = {0.0f, 0.0f, 80.0f, 24.0f};
    auto overflow = engine.layout_text(constrained);
    CHECK(overflow.overflowed);
    CHECK(overflow.metrics.line_count == 1);
}

TEST_CASE("Wrapping respects no-break spaces and CJK line break opportunities")
{
    init_linebreak();

    const std::string nbsp = "a\xC2\xA0"
                             "b";
    std::vector<char> nbsp_breaks(nbsp.size(), LINEBREAK_NOBREAK);
    set_linebreaks_utf8(reinterpret_cast<const utf8_t*>(nbsp.data()), nbsp.size(), "en",
                        nbsp_breaks.data());
    CHECK(std::ranges::none_of(nbsp_breaks, [](char brk) { return brk == LINEBREAK_ALLOWBREAK; }));

    const std::string cjk =
        "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x83\x86\xE3\x82\xAD\xE3\x82\xB9\xE3\x83\x88";
    std::vector<char> cjk_breaks(cjk.size(), LINEBREAK_NOBREAK);
    set_linebreaks_utf8(reinterpret_cast<const utf8_t*>(cjk.data()), cjk.size(), "ja",
                        cjk_breaks.data());
    CHECK(std::ranges::any_of(cjk_breaks, [](char brk) { return brk == LINEBREAK_ALLOWBREAK; }));
}

TEST_CASE(
    "Glyph rasterization and atlas upload preserve grayscale coverage and transparent padding")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);

    const uint32_t glyph_id = engine.glyph_index(font, U'A');
    REQUIRE(glyph_id != 0);
    auto bitmap = engine.rasterize_glyph(font, glyph_id, 24.4f);
    REQUIRE(bitmap);
    CHECK(bitmap->coverage.size() == static_cast<size_t>(bitmap->width) * bitmap->height);
    CHECK(std::ranges::any_of(bitmap->coverage,
                              [](uint8_t value) { return value > 0 && value < 255; }));

    auto upload = noveltea::text::make_padded_glyph_upload(*bitmap, 1);
    REQUIRE(upload.width == bitmap->width + 2);
    REQUIRE(upload.height == bitmap->height + 2);
    for (uint16_t x = 0; x < upload.width; ++x) {
        CHECK(upload.pixels[x] == 0);
        const size_t bottom = static_cast<size_t>(upload.height - 1u) * upload.width + x;
        CHECK(upload.pixels[bottom] == 0);
    }
    for (uint16_t y = 0; y < upload.height; ++y) {
        CHECK(upload.pixels[static_cast<size_t>(y) * upload.width] == 0);
        const size_t right = static_cast<size_t>(y) * upload.width + upload.width - 1u;
        CHECK(upload.pixels[right] == 0);
    }
    REQUIRE(upload.pixels.size() == static_cast<size_t>(upload.width) * upload.height);
    for (size_t y = 0; y < bitmap->height; ++y)
        for (size_t x = 0; x < bitmap->width; ++x)
            CHECK(upload.pixels[(y + upload.glyph_y) * upload.width + x + upload.glyph_x] ==
                  bitmap->coverage[y * bitmap->width + x]);

    CHECK(noveltea::text::normalize_raster_pixel_size(24.4f) == 24);
    CHECK(noveltea::text::normalize_raster_pixel_size(24.6f) == 25);
    CHECK(noveltea::text::glyph_cache_pixel_size_key(24.4f) ==
          noveltea::text::glyph_cache_pixel_size_key(24.49f));
}

TEST_CASE("Non-Latin glyph IDs rasterize when the font contains them")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);

    const uint32_t e_acute = engine.glyph_index(font, 0x00E9);
    REQUIRE(e_acute != 0);
    auto bitmap = engine.rasterize_glyph(font, e_acute, 24.0f);
    REQUIRE(bitmap);
    CHECK(bitmap->width > 0);
    CHECK(bitmap->height > 0);
    CHECK(std::ranges::any_of(bitmap->coverage, [](uint8_t value) { return value != 0; }));
}

TEST_CASE("Small grayscale glyphs use physical quarter-pixel phases without contaminating the face")
{
    using namespace noveltea::text;
    auto assets = make_assets();
    TextEngine engine(assets);
    const auto font = engine.load_font(FontDesc{std::string(kSystemFontAsset)});
    REQUIRE(font);
    const auto id = engine.glyph_index(font, 'A');
    REQUIRE(id != 0);
    CHECK(physical_subpixel_phase(10.0f) == 0);
    CHECK(physical_subpixel_phase(10.25f) == 1);
    CHECK(physical_subpixel_phase(10.5f) == 2);
    CHECK(physical_subpixel_phase(10.75f) == 3);
    CHECK(physical_subpixel_phase(-0.25f) == 3);
    CHECK(physical_subpixel_phase(-0.00000001f) == 3);
    CHECK(physical_subpixel_phase(7.5f * 1.5f) == 1);
    CHECK(physical_subpixel_phase(7.25f * 2.0f) == 2);
    CHECK(select_glyph_raster_mode(24.0f, false) == GlyphRasterMode::Grayscale);
    CHECK(select_glyph_raster_mode(24.0f * 1.5f, false) == GlyphRasterMode::Sdf);
    CHECK(select_glyph_raster_mode(16.0f * 2.0f, false) == GlyphRasterMode::Grayscale);
    CHECK(select_glyph_raster_mode(32.01f, false) == GlyphRasterMode::Sdf);
    CHECK(select_glyph_raster_mode(12.0f, true) == GlyphRasterMode::Sdf);

    for (float scale : {1.0f, 1.5f, 2.0f}) {
        GlyphRasterRequest request{16.0f * scale};
        const auto before = engine.layout_text(make_text(font, "AV", 16.0f), scale);
        const auto phase_zero = engine.rasterize_glyph(font, id, request);
        REQUIRE(phase_zero);
        for (uint8_t phase : {1, 2, 3}) {
            request.subpixel_phase = phase;
            const auto shifted = engine.rasterize_glyph(font, id, request);
            REQUIRE(shifted);
            CHECK(shifted->coverage != phase_zero->coverage);
            CHECK(shifted->advance.x == phase_zero->advance.x);
        }
        request.subpixel_phase = 0;
        const auto repeated = engine.rasterize_glyph(font, id, request);
        REQUIRE(repeated);
        CHECK(repeated->coverage == phase_zero->coverage);
        const auto after = engine.layout_text(make_text(font, "AV", 16.0f), scale);
        CHECK(after.metrics.width == before.metrics.width);
    }
}

TEST_CASE("SDF glyphs have canonical dimensions, signed coverage and a zero guard band")
{
    using namespace noveltea::text;
    auto assets = make_assets();
    assets.mount_directory("fixtures", std::string(NOVELTEA_SOURCE_DIR) + "/tests/assets/fonts");
    TextEngine engine(assets);
    const auto font = engine.load_font(FontDesc{std::string(kSystemFontAsset)});
    REQUIRE(font);
    const auto id = engine.glyph_index(font, 'A');
    const auto a = engine.rasterize_glyph(
        font, id, GlyphRasterRequest{20.0f, TextFontRegular, GlyphRasterMode::Sdf, 3});
    const auto b = engine.rasterize_glyph(
        font, id, GlyphRasterRequest{96.0f, TextFontRegular, GlyphRasterMode::Sdf});
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->raster_pixel_size == 48);
    CHECK(a->sdf_px_range == 8.0f);
    CHECK(a->coverage == b->coverage);
    CHECK(a->bearing_x == b->bearing_x);
    CHECK(a->bearing_y == b->bearing_y);
    CHECK(std::ranges::any_of(a->coverage, [](uint8_t v) { return v > 128; }));
    CHECK(std::ranges::any_of(a->coverage, [](uint8_t v) { return v < 128; }));
    const auto upload = make_padded_glyph_upload(*a, kSdfGuardBand);
    REQUIRE(upload.width == a->width + 4);
    REQUIRE(upload.height == a->height + 4);
    REQUIRE(upload.pixels.size() == static_cast<size_t>(upload.width) * upload.height);
    for (size_t y = 0; y < upload.height; ++y) {
        for (size_t x = 0; x < upload.width; ++x) {
            const size_t i = y * upload.width + x;
            if (x < 2 || y < 2 || x >= upload.width - 2 || y >= upload.height - 2)
                CHECK(upload.pixels[i] == 0);
            else
                CHECK(upload.pixels[i] == a->coverage[(y - 2) * a->width + x - 2]);
        }
    }

    const auto bitmap_font = engine.load_font(FontDesc{"fixtures:/FallbackPrimary.bdf"});
    REQUIRE(bitmap_font);
    const auto bitmap_id = engine.glyph_index(bitmap_font, 'A');
    REQUIRE(bitmap_id != 0);
    const auto fallback = engine.rasterize_glyph(
        bitmap_font, bitmap_id, GlyphRasterRequest{8.0f, TextFontRegular, GlyphRasterMode::Sdf});
    const auto grayscale = engine.rasterize_glyph(bitmap_font, bitmap_id, 8.0f);
    REQUIRE(fallback);
    REQUIRE(grayscale);
    CHECK(fallback->sdf_px_range == 0.0f);
    CHECK(fallback->raster_pixel_size == 8);
    CHECK(fallback->coverage == grayscale->coverage);
}

TEST_CASE("Synthetic bold SDF preserves the filled glyph silhouette")
{
    using namespace noveltea::text;
    auto assets = make_assets();
    TextEngine engine(assets);
    const auto font =
        engine.load_font(FontDesc{std::string(kSystemFontAsset), 0, HintingMode::None});
    REQUIRE(font);
    const auto coverage_at = [](const GlyphBitmap& bitmap, int x, int y) {
        const auto column = x - bitmap.bearing_x;
        const auto row = bitmap.bearing_y - y;
        if (column < 0 || row < 0 || column >= static_cast<int>(bitmap.width) ||
            row >= static_cast<int>(bitmap.height))
            return uint8_t{0};
        return bitmap.coverage[static_cast<size_t>(row) * bitmap.width + column];
    };
    for (const auto style : {uint32_t{TextFontBold}, uint32_t{TextFontBold | TextFontItalic}}) {
        for (const char letter : std::string_view{"boldABeg"}) {
            CAPTURE(letter, style);
            const auto id = engine.glyph_index(font, letter);
            REQUIRE(id);
            const auto grayscale = engine.rasterize_glyph(
                font, id, GlyphRasterRequest{static_cast<float>(kSdfPixelSize), style});
            const auto sdf = engine.rasterize_glyph(
                font, id, GlyphRasterRequest{96.0f, style, GlyphRasterMode::Sdf});
            REQUIRE(grayscale);
            REQUIRE(sdf);
            REQUIRE(sdf->sdf_px_range == kSdfSpread);
            REQUIRE(sdf->raster_pixel_size == kSdfPixelSize);
            size_t solid = 0, holes = 0, false_fill = 0;
            for (uint32_t row = 0; row < sdf->height; ++row) {
                for (uint32_t column = 0; column < sdf->width; ++column) {
                    const int x = sdf->bearing_x + static_cast<int>(column);
                    const int y = sdf->bearing_y - static_cast<int>(row);
                    const auto gray = coverage_at(*grayscale, x, y);
                    const auto distance = coverage_at(*sdf, x, y);
                    solid += gray >= 245;
                    holes += gray >= 245 && distance < 128;
                    false_fill += gray == 0 && distance >= 128;
                }
            }
            CHECK(solid > 0);
            CHECK(holes == 0);
            CHECK(false_fill == 0);
            const auto repeated = engine.rasterize_glyph(
                font, id, GlyphRasterRequest{20.0f, style, GlyphRasterMode::Sdf, 3});
            REQUIRE(repeated);
            CHECK(repeated->coverage == sdf->coverage);
            CHECK(repeated->bearing_x == sdf->bearing_x);
            CHECK(repeated->bearing_y == sdf->bearing_y);
        }
    }
}

TEST_CASE("OpenType feature tags reach both plain and styled shaping")
{
    using namespace noveltea::text;
    auto assets = make_assets();
    assets.mount_directory("lab", std::string(NOVELTEA_SOURCE_DIR) +
                                      "/tests/projects/feature-lab/assets/fonts");
    TextEngine engine(assets);
    FontFamilyDesc family;
    family.alias = "body";
    family.regular = FontDesc{"lab:/DejaVuSans.ttf"};
    REQUIRE(engine.register_font_family(family));
    const auto font = engine.resolve_font("body", TextFontRegular).face;
    REQUIRE(font);
    auto text = make_text(font, "office", 32.0f);
    text.style.open_type_features = {{"liga", 1}};
    const auto enabled = glyphs_for(engine.layout_text(text));
    text.style.open_type_features = {{"liga", 0}};
    const auto disabled = glyphs_for(engine.layout_text(text));
    CHECK(enabled.size() < disabled.size());
    text.value = "AV";
    text.style.open_type_features = {{"kern", 0}};
    const auto unkerned = engine.layout_text(text).metrics.width;
    text.style.open_type_features = {{"kern", 1}};
    CHECK(engine.layout_text(text).metrics.width < unkerned);

    StyledText styled;
    styled.value = "office שלום";
    styled.bounds = {0, 0, 500, 0};
    TextSpan span;
    span.source_byte_end = static_cast<uint32_t>(styled.value.size());
    span.font_alias = "body";
    span.open_type_features = {{"liga", 0}, {"kern", 1}, {"tnum", 1}, {"smcp", 1}};
    styled.spans.push_back(span);
    const auto without = glyphs_for(engine.layout_text(styled));
    styled.spans.front().open_type_features.front().value = 1;
    const auto with = glyphs_for(engine.layout_text(styled));
    CHECK(with.size() < without.size());
    for (const auto& glyph : with) {
        CHECK(is_utf8_boundary(styled.value, glyph.source_byte_begin));
        CHECK(is_utf8_boundary(styled.value, glyph.source_byte_end));
    }

    FontFamilyDesc cjk;
    cjk.alias = "cjk";
    cjk.regular = FontDesc{"lab:/ipag.ttf"};
    REQUIRE(engine.register_font_family(cjk));
    styled.value = "office 日本語 שלום";
    styled.bounds.width = 105.0f;
    styled.wrap = TextWrap::Word;
    styled.fallback_font_aliases = {"cjk"};
    styled.spans.front().source_byte_end = static_cast<uint32_t>(styled.value.size());
    const auto multilingual = engine.layout_text(styled);
    REQUIRE(multilingual.lines.size() > 1);
    bool rtl = false;
    for (const auto& line : multilingual.lines) {
        CHECK(is_utf8_boundary(styled.value, line.source_byte_begin));
        CHECK(is_utf8_boundary(styled.value, line.source_byte_end));
        for (const auto& run : line.visual_runs) {
            rtl |= run.direction == TextDirection::RightToLeft;
            for (const auto& glyph : run.glyphs) {
                CHECK(glyph.glyph_id != 0);
                CHECK(is_utf8_boundary(styled.value, glyph.source_byte_begin));
                CHECK(is_utf8_boundary(styled.value, glyph.source_byte_end));
            }
        }
    }
    CHECK(rtl);
}

TEST_CASE("Explicit smcp and tnum tags activate their own OpenType substitutions")
{
    using namespace noveltea::text;
    auto assets = make_assets();
    assets.mount_directory("lab", std::string(NOVELTEA_SOURCE_DIR) +
                                      "/tests/projects/feature-lab/assets/fonts");
    TextEngine engine(assets);
    const FontDesc source{"lab:/DejaVuSans.ttf"};
    const auto original = engine.load_font(source);
    REQUIRE(original);
    const auto lower = engine.glyph_index(original, 'a');
    const auto small_cap = engine.glyph_index(original, 0x1d00);
    const auto proportional = engine.glyph_index(original, 0x00b9);
    const auto tabular = engine.glyph_index(original, '1');
    REQUIRE(lower != 0);
    REQUIRE(small_cap != 0);
    REQUIRE(proportional != 0);
    REQUIRE(tabular != 0);
    auto blob = assets.read_binary(source.asset_path.generic_string());
    REQUIRE(blob);
    FontFamilySourceBytes sources;
    sources.regular = font_with_feature_witness(
        std::move(blob.value->bytes), static_cast<uint16_t>(lower),
        static_cast<uint16_t>(small_cap), static_cast<uint16_t>(proportional),
        static_cast<uint16_t>(tabular));
    FontFamilyDesc desc;
    desc.alias = "feature-witness";
    desc.regular = FontDesc{"test:/feature-witness.ttf"};
    const auto family = engine.register_private_font_family(desc, std::move(sources));
    REQUIRE(family);
    const auto face = engine.resolve_font(family, TextFontRegular).face;
    REQUIRE(face);
    auto text = make_text(face, "a¹", 32.0f);
    const auto baseline = glyphs_for(engine.layout_text(text));
    REQUIRE(baseline.size() == 2);
    CHECK(baseline[0].glyph_id == lower);
    CHECK(baseline[1].glyph_id == proportional);
    text.style.open_type_features = {{"smcp", 1}};
    const auto small_caps = glyphs_for(engine.layout_text(text));
    REQUIRE(small_caps.size() == 2);
    CHECK(small_caps[0].glyph_id == small_cap);
    CHECK(small_caps[1].glyph_id == proportional);
    text.style.open_type_features = {{"tnum", 1}};
    const auto tabular_figures = glyphs_for(engine.layout_text(text));
    REQUIRE(tabular_figures.size() == 2);
    CHECK(tabular_figures[0].glyph_id == lower);
    CHECK(tabular_figures[1].glyph_id == tabular);
    text.style.open_type_features = {{"smcp", 1}, {"tnum", 1}};
    const auto both = glyphs_for(engine.layout_text(text));
    REQUIRE(both.size() == 2);
    CHECK(both[0].glyph_id == small_cap);
    CHECK(both[1].glyph_id == tabular);
    CHECK(both[1].source_byte_begin == 1);
    CHECK(both[1].source_byte_end == 3);
}

TEST_CASE("Glyph atlas pins frame references, bounds overflow, and reclaims least-recent pages")
{
    using namespace noveltea::text;
    using Status = GlyphAtlasPool::Status;
    {
        GlyphAtlasPool pool;
        constexpr auto extent = GlyphAtlasPool::page_extent - 2 * GlyphAtlasPool::padding;
        constexpr size_t soft_pages = 8;
        constexpr size_t hard_pages = 16;
        for (size_t i = 0; i < hard_pages; ++i) {
            const auto tier = i == 0 ? GlyphRasterMode::Sdf : GlyphRasterMode::Grayscale;
            const auto allocation = pool.allocate(extent, extent, tier);
            REQUIRE(allocation.rect);
            CHECK(allocation.rect->page == i);
            CHECK(allocation.status == (i < soft_pages ? Status::Admitted : Status::Overflow));
            CHECK_FALSE(allocation.recycled);
        }
        CHECK(pool.resident_bytes() == GlyphAtlasPool::hard_budget);
        CHECK(pool.allocate(extent, extent, GlyphRasterMode::Grayscale).status ==
              Status::Saturated);
        CHECK(pool.allocate(65535, extent, GlyphRasterMode::Grayscale).status == Status::Oversized);
        CHECK(pool.resident_bytes() == GlyphAtlasPool::hard_budget);
        const auto evicted = pool.begin_frame();
        CHECK(evicted.size() == hard_pages - soft_pages);
        REQUIRE_FALSE(evicted.empty());
        CHECK(evicted.front() == 1);
        CHECK(std::ranges::find(evicted, 0) == evicted.end());
        CHECK(pool.resident_bytes() == GlyphAtlasPool::soft_budget);
        const auto recycled = pool.allocate(extent, extent, GlyphRasterMode::Grayscale);
        REQUIRE(recycled.rect);
        CHECK(recycled.recycled);
        CHECK(recycled.rect->page == hard_pages - soft_pages + 1);
        CHECK(pool.resident_bytes() == GlyphAtlasPool::soft_budget);
    }
}

TEST_CASE("Font decoration metrics use the resolved face and physical size")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const auto font = engine.load_font(FontDesc{std::string(kSystemFontAsset)});
    REQUIRE(font);
    const auto small = engine.metrics(font, 24);
    const auto large = engine.metrics(font, 48);
    CHECK(small.underline_position < 0);
    CHECK(small.strike_position > 0);
    CHECK(small.underline_thickness > 0);
    CHECK(small.strike_thickness > 0);
    CHECK(large.underline_position == Catch::Approx(small.underline_position * 2).margin(0.05));
    CHECK(large.strike_position == Catch::Approx(small.strike_position * 2).margin(0.05));
}

TEST_CASE("Wrapping, alignment, justification, and repeated layout are stable")
{
    auto assets = make_assets();
    noveltea::text::TextEngine engine(assets);
    const FontHandle font = engine.load_font(FontDesc{"system:/fonts/LiberationSans.ttf"});
    REQUIRE(font);

    Text wrapped = make_text(font, "one two three four five", 20.0f);
    wrapped.bounds.width = 95.0f;
    auto wrapped_layout = engine.layout_text(wrapped);
    CHECK(wrapped_layout.metrics.line_count > 1);
    CHECK(wrapped_layout.lines.front().source_byte_end < wrapped.value.size());

    Text centered = make_text(font, "center", 20.0f);
    centered.bounds.width = 240.0f;
    centered.align = TextAlign::Center;
    auto start = engine.layout_text(make_text(font, "center", 20.0f));
    auto center = engine.layout_text(centered);
    CHECK(glyphs_for(center).front().position.x > glyphs_for(start).front().position.x);

    Text end = centered;
    end.align = TextAlign::End;
    auto end_layout = engine.layout_text(end);
    CHECK(glyphs_for(end_layout).front().position.x > glyphs_for(center).front().position.x);

    Text justify = make_text(font, "a b\nc", 20.0f);
    justify.align = TextAlign::Justify;
    justify.bounds.width = 140.0f;
    auto justified = engine.layout_text(justify);
    REQUIRE(justified.lines.size() >= 2);
    CHECK(justified.lines.front().width == justify.bounds.width);

    auto repeated = engine.layout_text(wrapped);
    CHECK(repeated.metrics.width == wrapped_layout.metrics.width);
    CHECK(repeated.metrics.height == wrapped_layout.metrics.height);
    CHECK(repeated.metrics.line_count == wrapped_layout.metrics.line_count);
}

TEST_CASE("ShelfAtlasPacker creates non-overlapping pages")
{
    noveltea::text::ShelfAtlasPacker packer(16, 16, 1);
    const auto a = packer.add(6, 6);
    const auto b = packer.add(6, 6);
    const auto c = packer.add(14, 14);

    CHECK(a.page == 0);
    CHECK(b.page == 0);
    const bool disjoint = a.x + a.width <= b.x || b.x + b.width <= a.x || a.y + a.height <= b.y ||
                          b.y + b.height <= a.y;
    CHECK(disjoint);
    CHECK(c.page > 0);
    CHECK(packer.page_count() > 1);
}

TEST_CASE("Inline images keep one visual cluster and expand the line around its baseline")
{
    auto assets = make_assets();
    text::TextEngine engine(assets);
    REQUIRE(register_liberation_regular(engine));
    assets.mount_directory("lab", std::string(NOVELTEA_SOURCE_DIR) +
                                      "/tests/projects/feature-lab/assets/fonts");
    REQUIRE(engine.register_font_family(
        FontFamilyDesc{.alias = "hebrew", .regular = FontDesc{"lab:/DejaVuSans.ttf"}}));
    StyledText text;
    text.fallback_font_aliases = {"hebrew"};
    text.value = "A א\uFFFCב Z";
    const auto begin = static_cast<uint32_t>(text.value.find("\uFFFC"));
    TextSpan image;
    image.source_byte_begin = begin;
    image.source_byte_end = begin + 3;
    image.size = 20;
    image.icon = TextIcon{.size = {80, 40}, .align = TextIconAlign::Baseline};
    text.spans.push_back(image);
    const auto layout = engine.layout_text(text, 2);
    const auto glyphs = glyphs_for(layout);
    REQUIRE(glyphs.size() == 7);
    CHECK(glyphs[2].source_byte_begin == begin + 3);
    CHECK(glyphs[3].is_icon);
    CHECK(glyphs[3].source_byte_begin == begin);
    CHECK(glyphs[3].source_byte_end == begin + 3);
    CHECK(glyphs[3].advance.x == 80);
    CHECK(glyphs[3].offset.y == -40);
    CHECK(glyphs[4].source_byte_begin == begin - 2);
    CHECK(layout.lines.front().baseline == 40);
    CHECK(engine.unresolved_clusters(text).empty());

    text.value = "\uFFFC\uFFFC";
    text.spans[0].source_byte_begin = 0;
    text.spans[0].source_byte_end = 3;
    text.spans[0].icon->align = TextIconAlign::Center;
    text.spans.push_back(text.spans.front());
    text.spans[1].source_byte_begin = 3;
    text.spans[1].source_byte_end = 6;
    text.spans[1].icon->align = TextIconAlign::Bottom;
    text.bounds.width = 81;
    const auto wrapped = engine.layout_text(text);
    const auto icons = glyphs_for(wrapped);
    REQUIRE(wrapped.lines.size() == 2);
    REQUIRE(icons.size() == 2);
    const auto metrics = engine.metrics(icons.front().font, 20);
    CHECK(icons[0].offset.y == Catch::Approx(-20 - metrics.cap_height * 0.5f));
    CHECK(icons[1].offset.y == Catch::Approx(-40 - metrics.descender));
    CHECK(icons[1].position.y + icons[1].offset.y >=
          icons[0].position.y + icons[0].offset.y + 40 - 0.001f);
    CHECK(wrapped.metrics.height == Catch::Approx(80));

    text.value.insert(3, "\n");
    ++text.spans[1].source_byte_begin;
    ++text.spans[1].source_byte_end;
    const auto explicit_lines = engine.layout_text(text);
    REQUIRE(glyphs_for(explicit_lines).size() == 2);
    CHECK(explicit_lines.metrics.height == Catch::Approx(80));
}
