#include "noveltea/assets/region_mask_coverage.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace noveltea::assets;

TEST_CASE("Explicit masks use luminance only for wholly opaque images", "[region-mask]")
{
    const std::array<std::uint8_t, 16> rgba{0,   0,   0,   255, 255, 255, 255, 255,
                                            128, 128, 128, 255, 255, 0,   0,   255};
    auto mask = decode_region_mask_coverage(rgba, 2, 2);
    REQUIRE(mask);
    CHECK(mask->coverage == std::vector<std::uint8_t>{0, 255, 128, 54});
    CHECK(mask->luminance == std::vector<std::uint8_t>{0, 255, 128, 54});
    CHECK_FALSE(sample_region_mask_coverage(*mask, 0, 0, 0));
    CHECK(sample_region_mask_coverage(*mask, .9f, 0, .5f));
    CHECK(sample_region_mask_coverage(*mask, 0, .9f, .5f));
    CHECK_FALSE(sample_region_mask_coverage(*mask, 1, 1, .5f));
    CHECK(region_mask_highlight_bytes(*mask, .5f) == std::vector<std::uint8_t>{0, 255, 255, 0});

    auto transparent = rgba;
    transparent[3] = 128;
    transparent[7] = 0;
    mask = decode_region_mask_coverage(transparent, 2, 2);
    REQUIRE(mask);
    CHECK(mask->coverage == std::vector<std::uint8_t>{128, 0, 255, 255});
    CHECK(mask->luminance == std::vector<std::uint8_t>{0, 255, 128, 54});
    CHECK(sample_region_mask_coverage(*mask, 0, 0, .5f));
    CHECK_FALSE(sample_region_mask_coverage(*mask, .9f, 0, 0));
}

TEST_CASE("Indexed masks preserve discrete keys and transparent background", "[region-mask]")
{
    const std::array<std::uint8_t, 16> rgba{0, 0, 0, 255, 2, 2, 2, 128, 3, 3, 3, 0, 3, 3, 3, 255};
    const auto mask = decode_region_mask_coverage(rgba, 4, 1);
    REQUIRE(mask);
    CHECK(mask->indices == std::vector<std::uint8_t>{0, 2, 0, 3});
    CHECK_FALSE(mask->has_index(0));
    CHECK(mask->has_index(2));
    CHECK(mask->has_index(3));
    CHECK_FALSE(mask->has_index(1));
    CHECK_FALSE(sample_region_mask_coverage(*mask, .2499f, 0, 0, 2));
    CHECK(sample_region_mask_coverage(*mask, .25f, 0, 1, 2));
    CHECK_FALSE(sample_region_mask_coverage(*mask, .5f, 0, 0, 3));
    CHECK(sample_region_mask_coverage(*mask, 1, 1, 0, 3));
    CHECK_FALSE(sample_region_mask_coverage(*mask, 0, 0, 0, 0));
    CHECK_FALSE(sample_region_mask_coverage(*mask, -0.1f, 0, 0, 2));
    CHECK_FALSE(
        sample_region_mask_coverage(*mask, std::numeric_limits<float>::quiet_NaN(), 0, 0, 2));
    CHECK(region_mask_highlight_bytes(*mask, .5f, 2) == std::vector<std::uint8_t>{0, 255, 0, 0});
    CHECK(region_mask_highlight_bytes(*mask, .5f, 3) == std::vector<std::uint8_t>{0, 0, 0, 255});
    CHECK(region_mask_highlight_bytes(*mask, .5f, 4).empty());
    CHECK_FALSE(decode_region_mask_coverage(rgba, 2, 1));
    CHECK_FALSE(decode_region_mask_coverage(rgba, 0, 1));
}

TEST_CASE("R8 highlight upload uses exact CPU coverage, not tolerance", "[region-mask]")
{
    const std::array<std::uint8_t, 16> rgba{2, 2, 2, 255, 3, 3, 3, 128, 2, 2, 2, 0, 0, 0, 0, 255};
    const auto mask = decode_region_mask_coverage(rgba, 4, 1);
    REQUIRE(mask);
    for (const auto selection :
         {noveltea::core::InputRegionMaskSelection{noveltea::core::InputMaskMode::Indexed, .5f, 2},
          noveltea::core::InputRegionMaskSelection{noveltea::core::InputMaskMode::Indexed, .5f, 3},
          noveltea::core::InputRegionMaskSelection{noveltea::core::InputMaskMode::AlphaOrLuminance,
                                                   .75f, std::nullopt}}) {
        const auto bytes = decode_region_highlight_bytes(rgba, 4, 1, selection);
        REQUIRE(bytes.size() == 4);
        for (std::size_t i = 0; i < bytes.size(); ++i)
            CHECK((bytes[i] == 255) == sample_region_mask_coverage(*mask, (i + .5f) / 4, .5f,
                                                                   selection.threshold,
                                                                   selection.index));
    }
    CHECK(decode_region_highlight_bytes(rgba, 4, 1,
                                        {noveltea::core::InputMaskMode::Alpha, 0, std::nullopt}) ==
          std::vector<std::uint8_t>{255, 255, 255, 255});
    CHECK(
        decode_region_highlight_bytes(rgba, 4, 1, {noveltea::core::InputMaskMode::Indexed, .5f, 4})
            .empty());
}

TEST_CASE("Retained mask block summaries agree with every exact source texel", "[region-mask]")
{
    constexpr std::uint16_t width = 37, height = 29;
    std::vector<std::uint8_t> rgba(std::size_t{width} * height * 4);
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto i = (std::size_t{y} * width + x) * 4;
            rgba[i] = x < 16 ? 2 : x < 32 ? 3 : 255;
            rgba[i + 3] = x < 16 ? 255 : y < 16 ? 127 : (y % 2 ? 0 : 255);
        }
    const auto mask = decode_region_mask_coverage(rgba, width, height);
    REQUIRE(mask);
    REQUIRE(mask->spatial_index);
    const auto& index = *mask->spatial_index;
    CHECK(index.retained_bytes() <= RasterCoverageIndex::estimate_bytes(width, height, true));
    for (std::uint32_t side : {16u, 32u, 64u})
        for (std::uint32_t y = 0; y < height; y += side)
            for (std::uint32_t x = 0; x < width; x += side)
                for (const auto key :
                     {std::optional<std::uint8_t>{}, std::optional<std::uint8_t>{0},
                      std::optional<std::uint8_t>{2}, std::optional<std::uint8_t>{3},
                      std::optional<std::uint8_t>{255}, std::optional<std::uint8_t>{4}})
                    for (float threshold : {0.f, 127.f / 255.f, .5f, 1.f}) {
                        bool any = false, all = true;
                        for (auto sy = y; sy < std::min(std::uint32_t{height}, y + side); ++sy)
                            for (auto sx = x; sx < std::min(std::uint32_t{width}, x + side); ++sx) {
                                const auto covered = region_mask_texel_covered(
                                    *mask, std::size_t{sy} * width + sx, threshold, key);
                                any |= covered;
                                all &= covered;
                            }
                        const auto expected = all    ? std::optional{true}
                                              : !any ? std::optional{false}
                                                     : std::nullopt;
                        CHECK(index.classify(x, y, side, threshold, key, true) == expected);
                    }
    const auto alpha = RasterCoverageIndex::build(
        width, height, [](auto x, auto) { return std::uint8_t(x < 16 ? 0 : 255); },
        [](auto, auto) { return std::uint8_t{0}; }, false);
    REQUIRE(alpha);
    CHECK(alpha->classify(0, 0, 64, 0) == true);
    CHECK(alpha->classify(0, 0, 16, .5f) == false);
    CHECK(alpha->classify(16, 0, 16, .5f) == true);
    CHECK_FALSE(alpha->classify(0, 0, 64, .5f).has_value());
    CHECK(alpha->retained_bytes() <= RasterCoverageIndex::estimate_bytes(width, height, false));
}
