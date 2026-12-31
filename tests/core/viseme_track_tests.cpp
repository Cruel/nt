#include <noveltea/core/viseme_track.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <limits>

using namespace noveltea::core;

namespace {

float at(const VisemeWeights& weights, Viseme viseme)
{
    return weights[static_cast<std::size_t>(viseme)];
}

} // namespace

TEST_CASE("viseme IDs keep their canonical order")
{
    CHECK(viseme_from_name("sil") == Viseme::sil);
    CHECK(viseme_from_name("ou") == Viseme::ou);
    CHECK(static_cast<int>(Viseme::ou) == 14);
    CHECK_FALSE(viseme_from_name("OU"));
}

TEST_CASE("viseme weights round to the nearest 8-bit value")
{
    CHECK(quantize_viseme_weight(0) == 0);
    CHECK(quantize_viseme_weight(0.0019) == 0);
    CHECK(quantize_viseme_weight(0.002) == 1);
    CHECK(quantize_viseme_weight(0.5) == 128);
    CHECK(quantize_viseme_weight(0.3) == 77);
    CHECK(quantize_viseme_weight(1) == 255);
    CHECK(quantize_viseme_weight(7) == 255);
    CHECK(quantize_viseme_weight(-1) == 0);
    CHECK(quantize_viseme_weight(std::numeric_limits<double>::quiet_NaN()) == 0);
}

TEST_CASE("viseme sampling interpolates the union, holds and ends at rest")
{
    VisemeTrack track;
    track.append(100, std::array{VisemeWeight{Viseme::PP, 255}});
    track.append(200, std::array{VisemeWeight{Viseme::aa, 255}, VisemeWeight{Viseme::ou, 51}});
    track.append(400, std::array{VisemeWeight{Viseme::aa, 255}, VisemeWeight{Viseme::ou, 51}});
    REQUIRE(valid_viseme_track(track, 400));
    CHECK_FALSE(valid_viseme_track(track, 399));
    CHECK_FALSE(valid_viseme_track({}, 400));

    for (const double outside :
         {0.0, 99.9, 400.1, 1e12, -1.0, std::numeric_limits<double>::quiet_NaN()})
        CHECK(sample_viseme_track(track, outside) == VisemeWeights{});
    CHECK(sample_viseme_track({}, 0) == VisemeWeights{});

    CHECK(at(sample_viseme_track(track, 100), Viseme::PP) == 1.0F);
    const auto between = sample_viseme_track(track, 125);
    CHECK(at(between, Viseme::PP) == Catch::Approx(0.75));
    CHECK(at(between, Viseme::aa) == Catch::Approx(0.25));
    CHECK(at(between, Viseme::ou) == Catch::Approx(0.05));
    CHECK(at(between, Viseme::sil) == 0.0F);
    for (const double held : {200.0, 301.5, 400.0}) {
        const auto weights = sample_viseme_track(track, held);
        CHECK(at(weights, Viseme::aa) == Catch::Approx(1.0));
        CHECK(at(weights, Viseme::ou) == Catch::Approx(0.2));
        CHECK(at(weights, Viseme::PP) == 0.0F);
    }
}
