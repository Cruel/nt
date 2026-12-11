#include "rmlui_ppm_test_utils.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>

using namespace noveltea::test::rmlui;

TEST_CASE("nearest and linear image sampling produce distinct pixel readback")
{
    const Image image = read_ppm(std::filesystem::path(NOVELTEA_TEXTURE_SAMPLING_PPM));
    REQUIRE(image.width == 1920);
    REQUIRE(image.height == 1080);

    const std::array<int, 3> red{255, 0, 0};
    const std::array<int, 3> blue{0, 0, 255};
    const std::array<int, 3> purple{128, 0, 128};

    CHECK(close_to(image.pixel(497, 350), red, 8));
    CHECK(close_to(image.pixel(503, 350), blue, 8));
    CHECK(close_to(image.pixel(1420, 350), purple, 12));

    const auto linear_left = image.pixel(1410, 350);
    const auto linear_right = image.pixel(1430, 350);
    CHECK(linear_left[0] > linear_right[0]);
    CHECK(linear_left[2] < linear_right[2]);
}

TEST_CASE("R8 grayscale and canonical SDF glyph atlas samples and guard bands")
{
    const Image image = read_ppm(std::filesystem::path(NOVELTEA_TEXTURE_SAMPLING_PPM));
    REQUIRE(image.width == 1920);
    REQUIRE(image.height == 1080);
    const auto grayscale = image.pixel(280, 700);
    const auto sdf = image.pixel(880, 700);
    CHECK(grayscale[0] > 230);
    CHECK(sdf[0] > 128);
    CHECK(close_to(image.pixel(580, 700), {0, 0, 0}, 8));
    CHECK(close_to(image.pixel(1180, 700), {0, 0, 0}, 8));
}

TEST_CASE("ActiveText underline and strike draw continuous metric geometry")
{
    const Image image = read_ppm(std::filesystem::path(NOVELTEA_TEXTURE_SAMPLING_PPM));
    REQUIRE(image.width == 1920);
    REQUIRE(image.height == 1080);
    for (const int left : {200, 1120}) {
        int longest = 0;
        for (int y = 850; y < 1000; ++y) {
            int count = 0;
            for (int x = left; x < left + 240; ++x) {
                const auto pixel = image.pixel(x, y);
                if (pixel[1] > 180 && pixel[0] < 30 && pixel[2] < 30)
                    longest = std::max(longest, ++count);
                else
                    count = 0;
            }
        }
        CHECK(longest > 200);
    }
}

TEST_CASE("All four grayscale atlas phase samples match independent CPU coverage")
{
    const Image image = read_ppm(std::filesystem::path(NOVELTEA_TEXTURE_SAMPLING_PPM));
    REQUIRE(image.width == 1920);
    REQUIRE(image.height == 1080);
    std::array<int, 4> values{};
    for (size_t phase = 0; phase < values.size(); ++phase) {
        const int x = 250 + 400 * static_cast<int>(phase);
        const auto actual = image.pixel(x, 535);
        const auto reference = image.pixel(x + 160, 535);
        CHECK(std::abs(actual[0] - reference[0]) <= 8);
        values[phase] = actual[0];
    }
    std::sort(values.begin(), values.end());
    for (size_t i = 1; i < values.size(); ++i)
        CHECK(values[i] - values[i - 1] > 8);
}

TEST_CASE("ActiveText SDF style batches and offset shadow remain isolated")
{
    const Image image = read_ppm(std::filesystem::path(NOVELTEA_TEXTURE_SAMPLING_PPM));
    REQUIRE(image.width == 1920);
    REQUIRE(image.height == 1080);
    const auto count = [&](int left, int right, const auto& predicate) {
        int pixels = 0;
        for (int y = 20; y < 220; ++y)
            for (int x = left; x < right; ++x)
                if (predicate(image.pixel(x, y)))
                    ++pixels;
        return pixels;
    };
    const auto red = [](const auto& p) { return p[0] > 130 && p[1] < 50 && p[2] < 80; };
    const auto blue = [](const auto& p) { return p[2] > 50 && p[0] < 50 && p[1] < 50; };
    const auto green = [](const auto& p) { return p[1] > 130 && p[0] < 50 && p[2] < 50; };
    const auto yellow = [](const auto& p) { return p[0] > 130 && p[1] > 130 && p[2] < 50; };
    const auto magenta = [](const auto& p) { return p[0] > 50 && p[2] > 50 && p[1] < 50; };
    const auto white = [](const auto& p) { return p[0] > 230 && p[1] > 230 && p[2] > 230; };
    CHECK(count(175, 340, white) > 30);
    CHECK(count(175, 340, red) > 20);
    CHECK(count(175, 340, blue) > 10);
    CHECK(count(415, 580, green) > 30);
    CHECK(count(775, 940, white) > 30);
    CHECK(count(775, 940, yellow) > 20);
    CHECK(count(775, 940, magenta) > 10);
    CHECK(count(775, 940, green) == 0);
    CHECK(count(340, 415, green) == 0);
    // The offset green shadow has exactly one allowed destination. Any green
    // in an adjacent glyph, the source tile, or an otherwise empty gap is bleed.
    CHECK(count(0, 415, green) == 0);
    CHECK(count(580, 1920, green) == 0);
    CHECK(count(1375, 1780, white) == 0);
    CHECK(count(1375, 1780, green) == 0);
}

TEST_CASE("ActiveText UI target preserves four physical subpixel phases")
{
    const Image image = read_ppm(std::filesystem::path(NOVELTEA_TEXTURE_SAMPLING_PPM));
    REQUIRE(image.width == 1920);
    REQUIRE(image.height == 1080);
    std::array<std::vector<std::uint8_t>, 4> samples;
    for (std::size_t phase = 0; phase < samples.size(); ++phase) {
        const int left = 192 + 400 * static_cast<int>(phase);
        auto& sample = samples[phase];
        for (int y = 760; y < 840; ++y)
            for (int x = left; x < left + 120; ++x)
                sample.push_back(image.rgb[(static_cast<std::size_t>(y) * image.width + x) * 3]);
        CHECK(std::ranges::count_if(sample, [](auto value) { return value > 180; }) > 100);
        for (std::size_t prior = 0; prior < phase; ++prior)
            CHECK(sample != samples[prior]);
    }
}
