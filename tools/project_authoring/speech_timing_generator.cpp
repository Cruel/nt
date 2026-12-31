#include "speech_timing_generator.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <string_view>

namespace noveltea::authoring {
namespace {

constexpr std::uint32_t frame_ms = 10;
// Shorter gaps are ordinary stops between syllables, such as before a "t".
constexpr std::uint32_t sustained_silence_ms = 180;
constexpr std::uint32_t minimum_speech_ms = 40;
// Scripts without spaces still get a marker this often.
constexpr std::size_t longest_unmarked_run = 6;

struct Interval {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
};

std::vector<Interval> find_speech(const SpeechAudio& audio)
{
    const std::size_t frame = std::max<std::size_t>(1, audio.sample_rate / (1000 / frame_ms));
    std::vector<float> loudness;
    for (std::size_t at = 0; at < audio.samples.size(); at += frame) {
        const auto end = std::min(at + frame, audio.samples.size());
        double sum = 0;
        for (auto index = at; index < end; ++index)
            sum += static_cast<double>(audio.samples[index]) * audio.samples[index];
        loudness.push_back(static_cast<float>(
            10.0 * std::log10(std::max(sum / static_cast<double>(end - at), 1e-10))));
    }
    if (loudness.empty())
        return {};
    auto sorted = loudness;
    std::ranges::sort(sorted);
    const auto floor = sorted[sorted.size() / 10];
    const auto loud = sorted[sorted.size() * 95 / 100];
    // A recording without a quiet part has no usable floor, so stay well below its loud level.
    const auto threshold = std::max(-55.0F, std::min(floor + (loud - floor) * 0.35F, loud - 18.0F));

    std::vector<Interval> speech;
    for (std::size_t index = 0; index < loudness.size(); ++index) {
        if (loudness[index] < threshold)
            continue;
        const auto begin = static_cast<std::uint32_t>(index * frame_ms);
        if (!speech.empty() && begin - speech.back().end < sustained_silence_ms)
            speech.back().end = begin + frame_ms;
        else
            speech.push_back({begin, begin + frame_ms});
    }
    std::erase_if(
        speech, [](const Interval& value) { return value.end - value.begin < minimum_speech_ms; });
    const auto duration = audio.duration_ms();
    for (auto& interval : speech)
        interval.end = std::min(interval.end, duration);
    return speech;
}

char32_t first_code_point(std::string_view text)
{
    const auto byte = [&](std::size_t index) {
        return index < text.size() ? static_cast<unsigned char>(text[index]) : 0U;
    };
    const auto lead = byte(0);
    if (lead < 0x80U)
        return lead;
    if (lead < 0xe0U)
        return ((lead & 0x1fU) << 6U) | (byte(1) & 0x3fU);
    if (lead < 0xf0U)
        return ((lead & 0x0fU) << 12U) | ((byte(1) & 0x3fU) << 6U) | (byte(2) & 0x3fU);
    return ((lead & 0x07U) << 18U) | ((byte(1) & 0x3fU) << 12U) | ((byte(2) & 0x3fU) << 6U) |
           (byte(3) & 0x3fU);
}

enum class Kind {
    Letter,
    Space,
    Pause, // punctuation where a speaker usually stops
    Mark   // other punctuation
};

Kind classify(std::string_view grapheme)
{
    const auto code = first_code_point(grapheme);
    if (code <= 0x20U || code == 0xa0U || (code >= 0x2000U && code <= 0x200bU) || code == 0x3000U)
        return Kind::Space;
    constexpr std::u32string_view pauses = U".,;:!?\u2026\u2014\u3001\u3002\uff01\uff0c\uff0e\uff1a"
                                           U"\uff1b\uff1f\u060c\u061b\u061f\u06d4\u0964";
    if (pauses.find(code) != std::u32string_view::npos)
        return Kind::Pause;
    if ((code < 0x80U && !(code >= U'0' && code <= U'9') && !(code >= U'A' && code <= U'Z') &&
         !(code >= U'a' && code <= U'z')) ||
        (code >= 0x2010U && code <= 0x205eU) || (code >= 0x3008U && code <= 0x3011U) ||
        code == 0xabU || code == 0xbbU)
        return Kind::Mark;
    return Kind::Letter;
}

enum class Break {
    None,
    Regular, // useful extra marker
    Word,
    Clause
};

// One boundary of the spoken text. Boundaries inside a `[say]` phrase have no displayed position.
struct Boundary {
    double weight = 0; // spoken amount before this boundary
    std::optional<std::uint32_t> display;
    Break kind = Break::None;
};

std::vector<Boundary> spoken_boundaries(const SpeechRealization& text)
{
    std::vector<Boundary> result;
    double weight = 0;
    Kind previous = Kind::Letter;
    bool clause = false;
    std::size_t run = 0;
    result.push_back({0, 0U, Break::None});
    for (const auto& phrase : text.phrases) {
        const auto starts = core::rich_text_grapheme_starts(phrase.spoken);
        if (starts.empty())
            continue;
        // Icons between two phrases belong to the pause before the later one.
        if (result.size() > 1)
            result.back().display = phrase.display_begin;
        for (std::size_t index = 0; index < starts.size(); ++index) {
            const auto end = index + 1 < starts.size() ? starts[index + 1] : phrase.spoken.size();
            const auto kind = classify(
                std::string_view(phrase.spoken).substr(starts[index], end - starts[index]));
            auto& before = result.back();
            if (kind == Kind::Letter && result.size() > 1) {
                if (clause)
                    before.kind = Break::Clause;
                else if (previous == Kind::Space)
                    before.kind = Break::Word;
                else if (run >= longest_unmarked_run)
                    before.kind = Break::Regular;
                if (before.kind != Break::None && before.display)
                    run = 0;
            }
            // Punctuation between digits, as in "3.5", is not a pause.
            clause = kind == Kind::Pause || (clause && kind != Kind::Letter);
            weight += kind == Kind::Letter ? 1.0 : kind == Kind::Space ? 0.2 : 0.0;
            ++run;
            previous = kind;
            Boundary boundary{weight, std::nullopt, Break::None};
            if (!phrase.pronunciation)
                boundary.display = phrase.display_begin + static_cast<std::uint32_t>(index) + 1;
            else if (index + 1 == starts.size())
                boundary.display = phrase.display_end;
            result.push_back(boundary);
        }
    }
    result.back().display = static_cast<std::uint32_t>(text.units.size());
    return result;
}

// Fills one gap between two fixed points of the text and the recording.
class IntervalDraft {
public:
    IntervalDraft(const std::vector<Boundary>& text, std::vector<SpeechTimingMarker>& output)
        : m_text(text), m_output(output)
    {
    }

    void fill(std::size_t first, std::size_t last, std::vector<Interval> speech,
              std::uint32_t first_display, std::uint32_t last_display)
    {
        mark(speech.front().begin, first_display);
        double voiced = 0;
        for (const auto& interval : speech)
            voiced += interval.end - interval.begin;
        const auto amount = m_text[last].weight - m_text[first].weight;
        auto from = first;
        double spoken_ms = 0;
        for (std::size_t index = 0; index < speech.size(); ++index) {
            auto to = last;
            spoken_ms += speech[index].end - speech[index].begin;
            if (index + 1 < speech.size())
                to = nearest_break(from, last, m_text[first].weight + amount * spoken_ms / voiced,
                                   amount);
            spread(from, to, speech[index], first_display, last_display);
            from = to;
        }
        mark(speech.back().end, last_display);
    }

private:
    // The place in the text that best explains a silence: near the expected amount of speech, and
    // preferably at punctuation or between words.
    [[nodiscard]] std::size_t nearest_break(std::size_t from, std::size_t last, double expected,
                                            double amount) const
    {
        auto best = from;
        double best_cost = std::abs(m_text[from].weight - expected) + amount;
        for (auto index = from + 1; index < last; ++index) {
            const auto& boundary = m_text[index];
            if (!boundary.display || boundary.kind == Break::None)
                continue;
            const double preference = boundary.kind == Break::Clause ? 0.0
                                      : boundary.kind == Break::Word ? 0.15
                                                                     : 0.3;
            const auto cost = std::abs(boundary.weight - expected) + amount * preference;
            if (cost < best_cost) {
                best = index;
                best_cost = cost;
            }
        }
        return best;
    }

    void spread(std::size_t from, std::size_t to, Interval speech, std::uint32_t low,
                std::uint32_t high)
    {
        const auto at = [&](std::size_t index) {
            return std::clamp(m_text[index].display.value_or(low), low, high);
        };
        if (from == to)
            return;
        if (m_text[from].display)
            mark(speech.begin, at(from));
        const auto amount = m_text[to].weight - m_text[from].weight;
        for (auto index = from + 1; index < to && amount > 0; ++index)
            if (m_text[index].display && m_text[index].kind != Break::None)
                mark(speech.begin + static_cast<std::uint32_t>(std::lround(
                                        (speech.end - speech.begin) *
                                        ((m_text[index].weight - m_text[from].weight) / amount))),
                     at(index));
        if (m_text[to].display)
            mark(speech.end, at(to));
    }

    void mark(std::uint32_t time, std::uint32_t grapheme)
    {
        const SpeechTimingMarker marker{time, grapheme, false};
        if (!m_output.empty()) {
            const auto& previous = m_output.back();
            if (time < previous.time_ms || grapheme < previous.grapheme ||
                (time == previous.time_ms && grapheme == previous.grapheme))
                return;
        }
        m_output.push_back(marker);
    }

    const std::vector<Boundary>& m_text;
    std::vector<SpeechTimingMarker>& m_output;
};

class EnergySpeechTimingGenerator final : public SpeechTimingGenerator {
public:
    [[nodiscard]] std::vector<SpeechTimingMarker>
    generate(const SpeechTimingRequest& request) const override
    {
        const auto duration = request.audio.duration_ms();
        const auto length = static_cast<std::uint32_t>(request.text.units.size());
        const auto text = spoken_boundaries(request.text);
        if (duration == 0 || length == 0 || text.size() < 2)
            return {};
        const auto speech = find_speech(request.audio);
        if (speech.empty())
            return {};

        std::vector<SpeechTimingMarker> result;
        IntervalDraft draft(text, result);
        std::size_t from = 0;
        std::uint32_t from_time = std::min(request.start_ms, duration);
        std::uint32_t from_display = 0;
        const auto fill_until = [&](std::size_t to, std::uint32_t to_time,
                                    std::uint32_t to_display) {
            if (to_time <= from_time || to_display <= from_display || to <= from)
                return;
            std::vector<Interval> inside;
            for (const auto& interval : speech) {
                const Interval clipped{std::max(interval.begin, from_time),
                                       std::min(interval.end, to_time)};
                if (clipped.end > clipped.begin)
                    inside.push_back(clipped);
            }
            if (inside.empty())
                inside.push_back({from_time, to_time});
            draft.fill(from, to, std::move(inside), from_display, to_display);
        };
        for (const auto& locked : request.locked) {
            const auto to = boundary_at(text, locked.grapheme);
            fill_until(to, locked.time_ms, locked.grapheme);
            // A draft can end exactly on the locked marker.
            while (!result.empty() && !result.back().locked &&
                   result.back().time_ms == locked.time_ms &&
                   result.back().grapheme == locked.grapheme)
                result.pop_back();
            result.push_back({locked.time_ms, locked.grapheme, true});
            from = to;
            from_time = locked.time_ms;
            from_display = locked.grapheme;
        }
        fill_until(text.size() - 1, duration, length);
        return result;
    }

private:
    static std::size_t boundary_at(const std::vector<Boundary>& text, std::uint32_t display)
    {
        std::size_t result = 0;
        for (std::size_t index = 0; index < text.size(); ++index)
            if (text[index].display && *text[index].display <= display)
                result = index;
        return result;
    }
};

} // namespace

std::uint32_t SpeechAudio::duration_ms() const
{
    return sample_rate == 0
               ? 0
               : static_cast<std::uint32_t>(samples.size() * std::uint64_t{1000} / sample_rate);
}

std::unique_ptr<SpeechTimingGenerator> make_energy_speech_timing_generator()
{
    return std::make_unique<EnergySpeechTimingGenerator>();
}

} // namespace noveltea::authoring
