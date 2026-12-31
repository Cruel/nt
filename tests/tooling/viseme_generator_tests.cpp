#include "viseme_generator.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>
#include <vector>

using namespace noveltea::authoring;
using noveltea::core::Viseme;

namespace {

constexpr std::uint32_t rate = 16'000;

// Builds test sounds from a buzz or noise passed through resonances, like a simple voice.
class Sound {
public:
    Sound& silence(int ms)
    {
        m_audio.samples.insert(m_audio.samples.end(), count(ms), 0.0F);
        return *this;
    }
    Sound& vowel(int ms, std::vector<double> formants, double level = 0.2, double pitch = 120)
    {
        std::vector<double> source;
        double phase = 0;
        double glottis = 0;
        for (std::size_t index = 0; index < count(ms); ++index) {
            phase += pitch / rate;
            const double pulse = phase >= 1 ? 1.0 : 0.0;
            phase -= std::floor(phase);
            glottis = 0.95 * glottis + pulse;
            source.push_back(glottis);
        }
        formants.push_back(3600);
        for (const auto formant : formants)
            resonate(source, formant, 60 + formant * 0.04);
        return add(source, level);
    }
    Sound& noise(int ms, double low, double high, double level)
    {
        std::vector<double> source(count(ms));
        for (double hz = low; hz < high; hz += 37) {
            m_seed = m_seed * 1103515245U + 12345U;
            const double start = (m_seed >> 8U) % 6283 / 1000.0;
            for (std::size_t index = 0; index < source.size(); ++index)
                source[index] += std::sin(start + 2 * std::numbers::pi * hz * index / rate);
        }
        return add(source, level);
    }
    [[nodiscard]] const SpeechAudio& audio() const { return m_audio; }

private:
    static std::size_t count(int ms) { return static_cast<std::size_t>(ms) * rate / 1000; }
    static void resonate(std::vector<double>& samples, double hz, double width)
    {
        const double radius = std::exp(-std::numbers::pi * width / rate);
        const double turn = 2 * radius * std::cos(2 * std::numbers::pi * hz / rate);
        double one = 0;
        double two = 0;
        for (auto& sample : samples) {
            const double value = sample + turn * one - radius * radius * two;
            two = one;
            one = value;
            sample = value;
        }
    }
    Sound& add(const std::vector<double>& source, double level)
    {
        double sum = 0;
        for (const auto value : source)
            sum += value * value;
        const double scale = level / std::sqrt(sum / static_cast<double>(source.size()));
        for (const auto value : source)
            m_audio.samples.push_back(static_cast<float>(value * scale));
        return *this;
    }

    SpeechAudio m_audio{rate, {}};
    std::uint32_t m_seed = 1;
};

const std::vector<double> aa{730, 1250, 2550};
const std::vector<double> ee{530, 1850, 2550};
const std::vector<double> ih{310, 2250, 2950};
const std::vector<double> oh{490, 900, 2500};
const std::vector<double> ou{320, 820, 2350};

std::vector<SpeechVisemeKeyframe> generate(const Sound& sound,
                                           const std::vector<SpeechVisemeKeyframe>& existing = {})
{
    return make_acoustic_viseme_generator()->generate({sound.audio(), existing});
}

// The strongest viseme at a time, sampled as the player does.
Viseme strongest(const std::vector<SpeechVisemeKeyframe>& keyframes, double time_ms)
{
    noveltea::core::VisemeTrack track;
    for (const auto& keyframe : keyframes) {
        std::vector<noveltea::core::VisemeWeight> weights;
        for (std::size_t index = 0; index < keyframe.weights.size(); ++index)
            if (const auto weight = noveltea::core::quantize_viseme_weight(keyframe.weights[index]))
                weights.push_back({static_cast<Viseme>(index), weight});
        track.append(keyframe.time_ms, weights);
    }
    REQUIRE(noveltea::core::valid_viseme_track(track, keyframes.back().time_ms));
    const auto weights = noveltea::core::sample_viseme_track(track, time_ms);
    return static_cast<Viseme>(std::ranges::max_element(weights) - weights.begin());
}

} // namespace

TEST_CASE("the acoustic generator separates silence, hiss, lips and vowels")
{
    Sound sound;
    sound.silence(300).vowel(200, aa).vowel(200, ee).vowel(200, ih).vowel(200, oh).vowel(200, ou);
    sound.noise(150, 5000, 7800, 0.08).vowel(200, aa).silence(60).vowel(200, aa);
    sound.noise(150, 2600, 4200, 0.08).vowel(200, ou).noise(150, 1500, 7900, 0.012).vowel(200, ee);
    sound.silence(400);
    const auto keyframes = generate(sound);
    REQUIRE_FALSE(keyframes.empty());
    CHECK(keyframes.front().time_ms == 0);
    CHECK(keyframes.back().time_ms == sound.audio().duration_ms());
    CHECK(keyframes == generate(sound));

    const std::vector<std::pair<double, Viseme>> expected{
        {150, Viseme::sil}, {400, Viseme::aa},  {600, Viseme::E},    {800, Viseme::ih},
        {1000, Viseme::oh}, {1200, Viseme::ou}, {1375, Viseme::SS},  {1550, Viseme::aa},
        {1680, Viseme::PP}, {1810, Viseme::aa}, {1985, Viseme::CH},  {2160, Viseme::ou},
        {2335, Viseme::FF}, {2510, Viseme::E},  {2800, Viseme::sil},
    };
    for (const auto& [time, viseme] : expected) {
        CAPTURE(time);
        CHECK(strongest(keyframes, time) == viseme);
    }
}

TEST_CASE("the acoustic generator handles silence, short sounds and other voices")
{
    Sound silence;
    silence.silence(700);
    const auto quiet = generate(silence);
    REQUIRE(quiet.size() == 2);
    CHECK(quiet[0].weights == quiet[1].weights);
    CHECK(strongest(quiet, 350) == Viseme::sil);

    CHECK(make_acoustic_viseme_generator()->generate({SpeechAudio{rate, {}}, {}}).empty());
    CHECK_FALSE(make_acoustic_viseme_generator()
                    ->generate({SpeechAudio{rate, std::vector<float>(40, 0.1F)}, {}})
                    .empty());

    // A shorter vocal tract and a higher pitch.
    Sound child;
    for (auto formants : {aa, ee, ih, oh, ou}) {
        for (auto& formant : formants)
            formant *= 1.18;
        child.vowel(200, formants, 0.2, 210);
    }
    const auto keyframes = generate(child);
    CHECK(strongest(keyframes, 100) == Viseme::aa);
    CHECK(strongest(keyframes, 300) == Viseme::E);
    CHECK(strongest(keyframes, 500) == Viseme::ih);
    CHECK(strongest(keyframes, 700) == Viseme::oh);
    CHECK(strongest(keyframes, 900) == Viseme::ou);
}

TEST_CASE("flicker between two vowels does not reach the mouth")
{
    Sound sound;
    sound.vowel(300, aa);
    for (int index = 0; index < 4; ++index)
        sound.vowel(20, ih).vowel(80, aa);
    const auto keyframes = generate(sound);
    CHECK(keyframes.size() <= 4);
    for (double time = 20; time < 680; time += 10)
        CHECK(strongest(keyframes, time) == Viseme::aa);
}

TEST_CASE("regeneration keeps locked keyframes and the curve between neighbours")
{
    Sound sound;
    sound.vowel(400, aa).noise(200, 5000, 7800, 0.08).vowel(400, ih).silence(300).vowel(300, ou);
    const auto draft = generate(sound);
    const auto locked = [](std::uint32_t time, Viseme viseme) {
        SpeechVisemeKeyframe result{time, {}, true};
        result.weights[static_cast<std::size_t>(viseme)] = 0.123;
        return result;
    };
    // The author replaced everything from 300 to 900 ms, and one place later.
    std::vector<SpeechVisemeKeyframe> edited{locked(300, Viseme::TH), locked(900, Viseme::RR),
                                             locked(1450, Viseme::kk)};
    for (const auto& keyframe : draft)
        if (keyframe.time_ms < 300 || (keyframe.time_ms > 900 && keyframe.time_ms != 1450))
            edited.push_back(keyframe);
    std::ranges::sort(edited, {}, &SpeechVisemeKeyframe::time_ms);

    const auto result = generate(sound, edited);
    CHECK(result == generate(sound, result));
    std::vector<SpeechVisemeKeyframe> kept;
    std::ranges::copy_if(result, std::back_inserter(kept), &SpeechVisemeKeyframe::locked);
    REQUIRE(kept.size() == 3);
    CHECK(kept[0] == locked(300, Viseme::TH));
    CHECK(kept[1] == locked(900, Viseme::RR));
    CHECK(kept[2] == locked(1450, Viseme::kk));
    CHECK(std::ranges::none_of(result, [](const auto& keyframe) {
        return keyframe.time_ms > 300 && keyframe.time_ms < 900;
    }));
    CHECK(strongest(result, 100) == Viseme::aa);
    CHECK(strongest(result, 1150) == Viseme::sil);
}
