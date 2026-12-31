#include <noveltea/core/compiled_project.hpp>
#include <noveltea/core/typography.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace noveltea::core;
using namespace noveltea::core::compiled;

namespace {
template<class Id> Id id(const char* value) { return Id::create(value).value(); }
} // namespace

TEST_CASE("Typography defaults require no authored records", "[typography]")
{
    const auto result = resolve_typography({}, {}, {}, {});
    REQUIRE(result);
    CHECK(result.value().font_family == id<FontFamilyId>("sys"));
    CHECK(result.value().size == 24);
    CHECK(result.value().line_height == 1.2);
    CHECK(result.value().letter_spacing == 0);
    CHECK(result.value().synthetic_styles);
}

TEST_CASE("Typography resolves inheritance, locale specificity and nested inline overrides",
          "[typography]")
{
    const auto body = id<TextStyleId>("body");
    const auto whisper = id<TextStyleId>("whisper");
    const auto display = id<FontFamilyId>("display");
    const auto alternate = id<FontFamilyId>("alternate");
    Typography typography;
    typography.default_font_family = display;
    typography.default_style = whisper;
    typography.font_families.emplace(display, FontFamilyDefinition{id<AssetId>("regular")});
    typography.font_families.emplace(alternate, FontFamilyDefinition{id<AssetId>("other")});
    typography.styles[body].fields.size = 40;
    typography.styles[body].fields.open_type_features = {{"kern", 1}, {"liga", 1}};
    typography.styles[body].fields.outline = TextOutline{{0, 0, 0, 1}, 3};
    typography.styles[body].locale_overrides["fr"].size_scale = 0.5;
    typography.styles[body].locale_overrides["fr"].letter_spacing = 2;
    typography.styles[whisper].extends = body;
    typography.styles[whisper].fields.open_type_features = {{"liga", 0}};
    typography.styles[whisper].fields.outline = TextOutline{{1, 0, 0, 1}, 1};
    typography.styles[whisper].locale_overrides["fr-CA"].size_scale = 0.75;
    typography.styles[whisper].locale_overrides["fr-CA"].font_family = alternate;
    const Localization localization{"fr", "fr", {{"fr", {}, true}, {"fr-CA", "fr", true}}, {}};

    auto result = resolve_typography(typography, localization, "fr-CA", {});
    REQUIRE(result);
    CHECK(result.value().size == 30);
    CHECK(result.value().font_family == alternate);
    CHECK(result.value().letter_spacing == 2);
    CHECK(result.value().open_type_features.at("kern") == 1);
    CHECK(result.value().open_type_features.at("liga") == 0);
    REQUIRE(result.value().outline);
    CHECK(result.value().outline->size == 1);
    CHECK(result.value().outline->color.r == 1);

    TypographyInlineOverride outer;
    outer.fields.size = 50;
    outer.fields.color = MaterialColorValue{0, 1, 0, 1};
    TypographyInlineOverride inner;
    inner.style = body;
    inner.fields.size = 32;
    result = resolve_typography(typography, localization, "fr-CA", {}, {outer, inner});
    REQUIRE(result);
    CHECK(result.value().font_family == display);
    CHECK(result.value().size == 32);
    CHECK(result.value().color == MaterialColorValue{});
    CHECK(result.value().open_type_features.at("liga") == 1);
}

TEST_CASE("Typography rejects cyclic styles and invalid references", "[typography]")
{
    const auto a = id<TextStyleId>("a");
    const auto b = id<TextStyleId>("b");
    Typography typography;
    typography.default_style = a;
    typography.styles[a].extends = b;
    typography.styles[b].extends = a;
    CHECK_FALSE(resolve_typography(typography, {}, {}, {}));
    typography.styles[b].extends.reset();
    typography.styles[b].fields.font_family = id<FontFamilyId>("missing");
    CHECK_FALSE(resolve_typography(typography, {}, {}, {}));
    typography.styles[b].fields.font_family.reset();
    typography.styles[b].fields.glow = TextGlow{{}, 7, 1};
    CHECK_FALSE(resolve_typography(typography, {}, {}, {}));
}

TEST_CASE("Font Family chooses real faces before synthesis and respects opt-out", "[typography]")
{
    const auto regular = id<AssetId>("regular");
    const auto bold = id<AssetId>("bold");
    const auto italic = id<AssetId>("italic");
    const auto combined = id<AssetId>("combined");
    FontFamilyDefinition family{regular, bold, italic, combined};
    auto selection = select_typography_face(family, true, true);
    CHECK(selection.asset == combined);
    CHECK_FALSE(selection.synthetic_bold);
    CHECK_FALSE(selection.synthetic_italic);
    family.bold_italic.reset();
    selection = select_typography_face(family, true, true);
    CHECK(selection.asset == italic);
    CHECK(selection.synthetic_bold);
    CHECK_FALSE(selection.synthetic_italic);
    family.synthetic_styles = false;
    selection = select_typography_face(family, true, true);
    CHECK(selection.asset == regular);
    CHECK_FALSE(selection.synthetic_bold);
    CHECK_FALSE(selection.synthetic_italic);
    CHECK(selection.unsatisfied_style);
}

TEST_CASE("Speech blip inheritance, character override, disablement, and validation bounds",
          "[typography][speech-blip]")
{
    const auto base = id<TextStyleId>("base");
    const auto child = id<TextStyleId>("child");
    const SpeechBlipConfig style_blip{.asset = id<AssetId>("blip-default"),
                                      .gain = 0.8,
                                      .cadence_graphemes = 2,
                                      .min_interval_ms = 50,
                                      .pitch_jitter = 0.1,
                                      .skip_whitespace = true,
                                      .skip_punctuation = true};
    const SpeechBlipConfig char_blip{.asset = id<AssetId>("blip-alice"),
                                     .gain = 0.6,
                                     .cadence_graphemes = 1,
                                     .min_interval_ms = 30,
                                     .pitch_jitter = 0.0,
                                     .skip_whitespace = false,
                                     .skip_punctuation = false};

    Typography typography;
    typography.default_style = child;
    typography.styles[base].fields.speech_blip = style_blip;
    typography.styles[child].extends = base;
    const auto resolved = resolve_typography(typography, {}, {}, {});
    REQUIRE(resolved);
    REQUIRE(resolved.value().speech_blip);
    CHECK(*resolved.value().speech_blip == style_blip);

    CHECK(resolve_speech_blip(resolved.value().speech_blip, std::nullopt) == style_blip);
    CHECK(resolve_speech_blip(resolved.value().speech_blip, SpeechBlipOverride{char_blip}) ==
          char_blip);
    CHECK_FALSE(
        resolve_speech_blip(resolved.value().speech_blip, SpeechBlipOverride{SpeechBlipDisabled{}})
            .has_value());
    CHECK(resolve_speech_blip(std::nullopt, SpeechBlipOverride{char_blip}) == char_blip);

    // Invalid bounds fail closed.
    auto bad = style_blip;
    bad.gain = 1.5;
    typography.styles[base].fields.speech_blip = bad;
    CHECK_FALSE(resolve_typography(typography, {}, {}, {}));
    bad = style_blip;
    bad.cadence_graphemes = 0;
    typography.styles[base].fields.speech_blip = bad;
    CHECK_FALSE(resolve_typography(typography, {}, {}, {}));
    bad = style_blip;
    bad.pitch_jitter = 0.6;
    typography.styles[base].fields.speech_blip = bad;
    CHECK_FALSE(resolve_typography(typography, {}, {}, {}));
}
