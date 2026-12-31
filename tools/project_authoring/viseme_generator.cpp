#include "viseme_generator.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numbers>

namespace noveltea::authoring {
namespace {

using core::Viseme;
using core::viseme_count;

constexpr std::uint32_t frame_ms = 10;
constexpr std::size_t mel_bands = 26;
constexpr std::size_t cepstral_count = 10;
// Shorter silences inside speech are the closure of a stop consonant.
constexpr std::size_t longest_closure = 12;
constexpr std::size_t shortest_closure = 2;
constexpr std::size_t shortest_segment = 5;
constexpr std::uint32_t transition_ms = 20;
constexpr double hiss_from_hz = 1500;
constexpr std::uint32_t locked_clearance_ms = 30;

constexpr std::array vowels{Viseme::aa, Viseme::E, Viseme::ih, Viseme::oh, Viseme::ou};
// Average adult resonances. The generator scales them to the length of the speaker's vocal tract.
constexpr std::array<std::array<double, 3>, vowels.size()> vowel_formants{
    {{730, 1250, 2550}, {530, 1850, 2550}, {310, 2250, 2950}, {490, 900, 2500}, {320, 820, 2350}}};
constexpr std::array speaker_scales{0.92, 1.0, 1.08, 1.16, 1.26};

using Cepstrum = std::array<double, cepstral_count>;
using VowelShares = std::array<double, vowels.size()>;

struct Frame {
    double level = -100; // dB
    double centroid = 0; // Hz
    double high_share = 0;
    double low_share = 0;
    double flatness = 0;  // of the hiss; close to 1 when no pitch stands out
    double crossings = 0; // share of samples where the sign changes
    Cepstrum cepstrum{};
    VowelShares vowel{};
};

void fourier_transform(std::vector<std::complex<double>>& values)
{
    const auto size = values.size();
    for (std::size_t index = 1, target = 0; index < size; ++index) {
        auto bit = size >> 1;
        for (; target & bit; bit >>= 1)
            target ^= bit;
        target ^= bit;
        if (index < target)
            std::swap(values[index], values[target]);
    }
    for (std::size_t length = 2; length <= size; length <<= 1) {
        const auto step = std::polar(1.0, -2.0 * std::numbers::pi / static_cast<double>(length));
        for (std::size_t start = 0; start < size; start += length) {
            std::complex<double> turn{1.0};
            for (std::size_t at = 0; at < length / 2; ++at) {
                const auto even = values[start + at];
                const auto odd = values[start + at + length / 2] * turn;
                values[start + at] = even + odd;
                values[start + at + length / 2] = even - odd;
                turn *= step;
            }
        }
    }
}

// Mel-frequency cepstral coefficients without the loudness term.
class MelCepstrum {
public:
    MelCepstrum(double sample_rate, std::size_t bins) : m_bands(bins)
    {
        const auto mel = [](double hz) { return 2595.0 * std::log10(1.0 + hz / 700.0); };
        const auto low = mel(80);
        const auto high = mel(std::min(7600.0, sample_rate / 2));
        for (std::size_t bin = 0; bin < bins; ++bin) {
            const auto hz = static_cast<double>(bin) * sample_rate / (2.0 * (bins - 1));
            m_bands[bin] = (mel(hz) - low) / (high - low) * (mel_bands + 1);
        }
    }

    [[nodiscard]] Cepstrum operator()(const std::vector<double>& power) const
    {
        std::array<double, mel_bands> energy{};
        for (std::size_t bin = 0; bin < power.size(); ++bin) {
            const auto position = m_bands[bin];
            if (position <= 0 || position >= mel_bands + 1)
                continue;
            const auto lower = static_cast<std::size_t>(position);
            const auto share = position - static_cast<double>(lower);
            if (lower >= 1)
                energy[lower - 1] += power[bin] * (1 - share);
            if (lower < mel_bands)
                energy[lower] += power[bin] * share;
        }
        // Weak bands carry noise rather than the shape of the mouth.
        const auto floor = std::max(1e-12, *std::ranges::max_element(energy) * 1e-4);
        Cepstrum result{};
        for (std::size_t order = 0; order < cepstral_count; ++order)
            for (std::size_t band = 0; band < mel_bands; ++band)
                result[order] += std::log(energy[band] + floor) *
                                 std::cos(std::numbers::pi * static_cast<double>(order + 1) *
                                          (static_cast<double>(band) + 0.5) / mel_bands) /
                                 mel_bands;
        return result;
    }

private:
    std::vector<double> m_bands;
};

double squared_distance(const Cepstrum& left, const Cepstrum& right)
{
    double result = 0;
    for (std::size_t index = 0; index < cepstral_count; ++index) {
        // The first term is mostly microphone tone, and the last ones mostly pitch.
        const auto weight = index == 0 ? 0.5 : 1.0 - 0.07 * static_cast<double>(index);
        result += weight * (left[index] - right[index]) * (left[index] - right[index]);
    }
    return result;
}

class Analysis {
public:
    explicit Analysis(const SpeechAudio& audio)
        : m_rate(audio.sample_rate), m_hop(std::max<std::size_t>(1, audio.sample_rate / 100)),
          m_window(m_hop * 5 / 2), m_size(transform_size(m_window)),
          m_cepstrum(m_rate, m_size / 2 + 1)
    {
        for (std::size_t start = 0; start < audio.samples.size(); start += m_hop)
            frames.push_back(measure(audio.samples, start));
        set_thresholds();
        classify_vowels();
    }

    std::vector<Frame> frames;
    double silence = 0;
    // Hiss is much weaker than a vowel, but still audible below the general limit.
    double hiss_silence = 0;
    double loud = 0;

private:
    static std::size_t transform_size(std::size_t window)
    {
        std::size_t result = 1;
        while (result < window)
            result <<= 1;
        return result;
    }

    [[nodiscard]] double bin_hz(std::size_t bin) const
    {
        return static_cast<double>(bin) * m_rate / static_cast<double>(m_size);
    }

    [[nodiscard]] Frame measure(const std::vector<float>& samples, std::size_t start) const
    {
        Frame result;
        const auto end = std::min(start + m_hop, samples.size());
        double sum = 0;
        for (auto at = start; at < end; ++at)
            sum += static_cast<double>(samples[at]) * samples[at];
        result.level = 10.0 * std::log10(std::max(sum / static_cast<double>(end - start), 1e-10));

        std::vector<std::complex<double>> plain(m_size);
        std::vector<std::complex<double>> flat(m_size);
        const auto sample = [&](std::ptrdiff_t at) {
            return at < 0 || at >= std::ssize(samples)
                       ? 0.0
                       : static_cast<double>(samples[static_cast<std::size_t>(at)]);
        };
        const auto first = static_cast<std::ptrdiff_t>(start) -
                           static_cast<std::ptrdiff_t>((m_window - m_hop) / 2);
        std::size_t changes = 0;
        for (std::size_t at = 0; at < m_window; ++at) {
            const auto position = first + static_cast<std::ptrdiff_t>(at);
            const auto value = sample(position);
            const auto previous = sample(position - 1);
            changes += (value < 0) != (previous < 0) ? 1 : 0;
            const auto taper =
                0.54 - 0.46 * std::cos(2.0 * std::numbers::pi * static_cast<double>(at) /
                                       static_cast<double>(m_window - 1));
            plain[at] = value * taper;
            // Cancels the natural slope of a voice.
            flat[at] = (value - 0.97 * previous) * taper;
        }
        result.crossings = static_cast<double>(changes) / static_cast<double>(m_window);
        fourier_transform(plain);
        fourier_transform(flat);
        std::vector<double> power(m_size / 2 + 1);
        double total = 1e-12;
        double logarithms = 0;
        double hiss = 1e-12;
        double count = 0;
        for (std::size_t bin = 1; bin < power.size(); ++bin) {
            const auto energy = std::norm(plain[bin]);
            const auto hz = bin_hz(bin);
            total += energy;
            if (hz >= hiss_from_hz) {
                hiss += energy;
                logarithms += std::log(energy + 1e-12);
                ++count;
            }
            result.centroid += energy * hz;
            result.high_share += hz >= 2500 ? energy : 0;
            result.low_share += hz < 600 ? energy : 0;
            power[bin] = std::norm(flat[bin]);
        }
        result.centroid /= total;
        result.high_share /= total;
        result.low_share /= total;
        if (count > 0)
            result.flatness = std::exp(logarithms / count) / (hiss / count);
        result.cepstrum = m_cepstrum(power);
        return result;
    }

    void set_thresholds()
    {
        std::vector<double> sorted;
        for (const auto& frame : frames)
            sorted.push_back(frame.level);
        std::ranges::sort(sorted);
        const auto floor = sorted[sorted.size() / 10];
        loud = sorted[sorted.size() * 95 / 100];
        // A recording without a quiet part has no usable floor, so stay well below its loud level.
        silence = std::max(-55.0, std::min(floor + (loud - floor) * 0.3, loud - 24.0));
        hiss_silence = std::min(silence, std::max({-65.0, floor + 8, loud - 38.0}));
    }

    [[nodiscard]] Cepstrum vowel_cepstrum(const std::array<double, 3>& formants, double scale) const
    {
        const std::array<std::array<double, 2>, 5> resonances{{{formants[0] * scale, 90},
                                                               {formants[1] * scale, 110},
                                                               {formants[2] * scale, 170},
                                                               {3600 * scale, 250},
                                                               {4600 * scale, 300}}};
        std::vector<double> power(m_size / 2 + 1);
        for (std::size_t bin = 0; bin < power.size(); ++bin) {
            power[bin] = 1;
            for (const auto& [center, width] : resonances) {
                const auto hz = bin_hz(bin);
                const auto side = center * center + width * width / 4;
                const auto real = side - hz * hz;
                power[bin] *= side * side / (real * real + width * width * hz * hz);
            }
        }
        return m_cepstrum(power);
    }

    void classify_vowels()
    {
        using Templates = std::array<Cepstrum, vowels.size()>;
        Templates best{};
        double best_cost = 0;
        // One speaker length for the whole recording. Fitting each frame would confuse the vowels.
        for (std::size_t scale = 0; scale < speaker_scales.size(); ++scale) {
            Templates candidate;
            for (std::size_t vowel = 0; vowel < vowels.size(); ++vowel)
                candidate[vowel] = vowel_cepstrum(vowel_formants[vowel], speaker_scales[scale]);
            double cost = 0;
            for (const auto& frame : frames) {
                if (frame.level < loud - 15 || frame.high_share > 0.4)
                    continue;
                double nearest = squared_distance(frame.cepstrum, candidate[0]);
                for (const auto& vowel : candidate)
                    nearest = std::min(nearest, squared_distance(frame.cepstrum, vowel));
                cost += nearest;
            }
            if (scale == 0 || cost < best_cost) {
                best = candidate;
                best_cost = cost;
            }
        }
        for (auto& frame : frames) {
            VowelShares distance;
            for (std::size_t vowel = 0; vowel < vowels.size(); ++vowel)
                distance[vowel] = squared_distance(frame.cepstrum, best[vowel]);
            const auto nearest = *std::ranges::min_element(distance);
            double total = 0;
            for (std::size_t vowel = 0; vowel < vowels.size(); ++vowel)
                total += frame.vowel[vowel] = std::exp((nearest - distance[vowel]) / 0.08);
            for (auto& share : frame.vowel)
                share /= total;
        }
    }

    double m_rate;
    std::size_t m_hop;
    std::size_t m_window;
    std::size_t m_size;
    MelCepstrum m_cepstrum;
};

struct Segment {
    std::size_t begin = 0;
    std::size_t end = 0;
    Viseme viseme = Viseme::sil;
    [[nodiscard]] std::size_t length() const { return end - begin; }
};

std::vector<Segment> runs(const std::vector<Viseme>& labels)
{
    std::vector<Segment> result;
    for (std::size_t index = 0; index < labels.size(); ++index)
        if (result.empty() || result.back().viseme != labels[index])
            result.push_back({index, index + 1, labels[index]});
        else
            result.back().end = index + 1;
    return result;
}

Viseme classify(const Analysis& analysis, std::size_t index)
{
    const auto& frame = analysis.frames[index];
    if (frame.high_share > 0.45 && frame.crossings > 0.2 && frame.level >= analysis.hiss_silence) {
        if (frame.flatness > 0.4 && frame.level < analysis.loud - 15)
            return Viseme::FF;
        return frame.centroid > 4300 ? Viseme::SS : Viseme::CH;
    }
    if (frame.level < analysis.silence)
        return Viseme::sil;
    // A hum through the nose is weaker than the vowels beside it and has little above 600 Hz.
    if (frame.low_share > 0.97) {
        const auto from = index < 12 ? 0 : index - 12;
        const auto to = std::min(index + 13, analysis.frames.size());
        for (auto near = from; near < to; ++near)
            if (analysis.frames[near].level > frame.level + 6 &&
                analysis.frames[near].low_share < 0.97)
                return Viseme::nn;
    }
    return vowels[static_cast<std::size_t>(std::ranges::max_element(frame.vowel) -
                                           frame.vowel.begin())];
}

// What follows a closure tells where it was made. Lips give no bright burst.
Viseme closure(const Analysis& analysis, std::size_t release)
{
    double centroid = 0;
    for (auto at = release; at < std::min(release + 2, analysis.frames.size()); ++at)
        centroid = std::max(centroid, analysis.frames[at].centroid);
    return centroid > 3000 ? Viseme::DD : centroid > 1600 ? Viseme::kk : Viseme::PP;
}

bool is_closure(Viseme viseme)
{
    return viseme == Viseme::PP || viseme == Viseme::DD || viseme == Viseme::kk;
}

std::vector<Viseme> label(const Analysis& analysis)
{
    const auto& frames = analysis.frames;
    std::vector<Viseme> labels;
    for (std::size_t index = 0; index < frames.size(); ++index)
        labels.push_back(classify(analysis, index));

    // The most common label nearby, so that single frames cannot flicker.
    auto smooth = labels;
    for (std::size_t index = 0; index < labels.size(); ++index) {
        std::array<int, viseme_count> votes{};
        const auto to = std::min(index + 3, labels.size());
        for (auto near = index < 2 ? 0 : index - 2; near < to; ++near)
            ++votes[static_cast<std::size_t>(labels[near])];
        const auto most = std::ranges::max_element(votes);
        if (labels[index] != Viseme::sil &&
            *most > votes[static_cast<std::size_t>(labels[index])] && most != votes.begin())
            smooth[index] = static_cast<Viseme>(most - votes.begin());
    }

    // A voiced stop does not fall silent, but it is a sudden dip between two louder sounds.
    for (std::size_t index = 6; index + 6 < frames.size(); ++index) {
        const auto side = [&](std::size_t from) {
            double level = -100;
            for (auto at = from; at < from + 5; ++at)
                level = std::max(level, frames[at].level);
            return level;
        };
        if (smooth[index] != Viseme::SS && smooth[index] != Viseme::CH &&
            smooth[index] != Viseme::FF &&
            frames[index].level + 14 < std::min(side(index - 6), side(index + 2)))
            smooth[index] = Viseme::sil;
    }
    for (const auto& run : runs(smooth)) {
        if (run.viseme != Viseme::sil || run.begin == 0 || run.end == smooth.size() ||
            run.length() > longest_closure || run.length() < shortest_closure)
            continue;
        std::fill(smooth.begin() + static_cast<std::ptrdiff_t>(run.begin),
                  smooth.begin() + static_cast<std::ptrdiff_t>(run.end),
                  closure(analysis, run.end));
    }
    return smooth;
}

// Joins segments that are too short to see to the longer neighbour.
std::vector<Segment> prune(const std::vector<Viseme>& labels, std::size_t shortest)
{
    const auto needed = [&](const Segment& segment) {
        return shortest == shortest_segment && is_closure(segment.viseme) ? shortest_closure
                                                                          : shortest;
    };
    auto segments = runs(labels);
    for (bool changed = true; changed && segments.size() > 1;) {
        changed = false;
        std::vector<Segment> kept;
        for (std::size_t index = 0; index < segments.size(); ++index) {
            const auto& segment = segments[index];
            const auto* next = index + 1 < segments.size() ? &segments[index + 1] : nullptr;
            if (!kept.empty() && kept.back().viseme == segment.viseme) {
                kept.back().end = segment.end;
            } else if (segment.length() >= needed(segment)) {
                kept.push_back(segment);
            } else if (next && (kept.empty() || next->length() > kept.back().length())) {
                segments[index + 1].begin = segment.begin;
                changed = true;
            } else if (!kept.empty()) {
                kept.back().end = segment.end;
                changed = true;
            }
        }
        segments = std::move(kept);
    }
    return segments;
}

double rounded(double weight) { return std::round(std::clamp(weight, 0.05, 1.0) * 20.0) / 20.0; }

SpeechVisemeWeights shape(const Analysis& analysis, const Segment& segment)
{
    SpeechVisemeWeights result{};
    const auto set = [&](Viseme viseme, double weight) {
        result[static_cast<std::size_t>(viseme)] = rounded(weight);
    };
    const auto vowel = std::ranges::find(vowels, segment.viseme);
    if (vowel == vowels.end()) {
        set(segment.viseme,
            segment.viseme == Viseme::sil || is_closure(segment.viseme) ? 1.0 : 0.8);
        return result;
    }
    double level = -100;
    VowelShares shares{};
    for (auto at = segment.begin; at < segment.end; ++at) {
        level = std::max(level, analysis.frames[at].level);
        for (std::size_t index = 0; index < vowels.size(); ++index)
            shares[index] +=
                analysis.frames[at].vowel[index] / static_cast<double>(segment.length());
    }
    const auto strength = 1.0 + (level - analysis.loud) * 0.02; // 0.6 at 20 dB below a loud vowel
    const auto main = static_cast<std::size_t>(vowel - vowels.begin());
    auto other = main == 0 ? std::size_t{1} : std::size_t{0};
    for (std::size_t index = 0; index < vowels.size(); ++index)
        if (index != main && shares[index] > shares[other])
            other = index;
    const auto blend = shares[other] > 0.2 ? std::min(shares[other], 0.4) : 0.0;
    set(segment.viseme, std::clamp(strength, 0.5, 1.0) * (1.0 - blend));
    if (blend > 0)
        set(vowels[other], std::clamp(strength, 0.5, 1.0) * blend);
    return result;
}

class AcousticVisemeGenerator final : public VisemeGenerator {
public:
    [[nodiscard]] std::string_view name() const override { return "noveltea-acoustic"; }

    [[nodiscard]] std::vector<SpeechVisemeKeyframe>
    generate(const VisemeRequest& request) const override
    {
        const auto duration = request.audio.duration_ms();
        if (duration == 0)
            return {};
        const auto locked = static_cast<std::size_t>(
            std::ranges::count_if(request.existing, &SpeechVisemeKeyframe::locked));
        const Analysis analysis(request.audio);
        const auto labels = label(analysis);
        for (auto shortest = shortest_segment;; shortest *= 2) {
            auto result =
                merge(draft(analysis, prune(labels, shortest), duration), request.existing);
            // Very long recordings get a coarser draft instead of none.
            if (result.size() <= core::viseme_track_max_keyframes ||
                locked == request.existing.size() || shortest > labels.size())
                return result.size() <= core::viseme_track_max_keyframes
                           ? result
                           : std::vector<SpeechVisemeKeyframe>{};
        }
    }

private:
    static std::vector<SpeechVisemeKeyframe>
    draft(const Analysis& analysis, const std::vector<Segment>& segments, std::uint32_t duration)
    {
        std::vector<SpeechVisemeKeyframe> result;
        const auto add = [&](std::uint32_t time, const SpeechVisemeWeights& weights) {
            if (result.empty() || time > result.back().time_ms)
                result.push_back({time, weights, false});
        };
        for (std::size_t index = 0; index < segments.size(); ++index) {
            const auto& segment = segments[index];
            const auto begin = static_cast<std::uint32_t>(segment.begin * frame_ms);
            const auto end = std::min(static_cast<std::uint32_t>(segment.end * frame_ms), duration);
            if (begin > end)
                continue;
            const auto weights = shape(analysis, segment);
            const auto edge = std::min(transition_ms, (end - begin) / 3);
            add(index == 0 ? 0 : begin + edge, weights);
            add(index + 1 == segments.size() ? duration : end - edge, weights);
        }
        return result;
    }

    static std::vector<SpeechVisemeKeyframe> merge(std::vector<SpeechVisemeKeyframe> generated,
                                                   std::span<const SpeechVisemeKeyframe> existing)
    {
        const SpeechVisemeKeyframe* previous = nullptr;
        bool neighbours = false;
        for (const auto& keyframe : existing) {
            if (!keyframe.locked) {
                neighbours = false;
                continue;
            }
            const auto from = neighbours ? previous->time_ms
                              : keyframe.time_ms < locked_clearance_ms
                                  ? 0
                                  : keyframe.time_ms - locked_clearance_ms;
            std::erase_if(generated, [&](const SpeechVisemeKeyframe& value) {
                return !value.locked && value.time_ms >= from &&
                       value.time_ms <= keyframe.time_ms + locked_clearance_ms;
            });
            previous = &keyframe;
            neighbours = true;
        }
        std::ranges::copy_if(existing, std::back_inserter(generated),
                             &SpeechVisemeKeyframe::locked);
        std::ranges::sort(generated, {}, &SpeechVisemeKeyframe::time_ms);
        return generated;
    }
};

} // namespace

std::unique_ptr<VisemeGenerator> make_acoustic_viseme_generator()
{
    return std::make_unique<AcousticVisemeGenerator>();
}

} // namespace noveltea::authoring
