#include <noveltea/core/dialogue_cues.hpp>
#include <noveltea/core/prepared_speech.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

using namespace noveltea::core;

namespace {

constexpr std::size_t directory = 36;
constexpr std::size_t payload = directory + 16;

RevealTimingTrack track(std::string line, std::vector<RevealTimingMarker> markers)
{
    return {{"talk", std::move(line), "voice", "en"}, {1, 2, 3}, {4, 5, 6}, 10, std::move(markers)};
}

std::vector<std::byte> sample()
{
    auto speech =
        PreparedSpeech::create({7, 8, 9}, 1000,
                               {track("b", {{0, 0}, {400, 4}, {400, 5}, {900, 5}, {1000, 10}}),
                                track("a", {{5, 1}, {6, 2}})});
    REQUIRE(speech);
    auto bytes = encode_prepared_speech(*speech.value_if());
    REQUIRE(bytes);
    return *bytes.value_if();
}

void put(std::vector<std::byte>& bytes, std::size_t offset, std::uint32_t value)
{
    for (std::size_t index = 0; index < 4; ++index)
        bytes.at(offset + index) = static_cast<std::byte>(value >> (8 * index));
}

} // namespace

TEST_CASE("Dialogue speech scrubs sample displayed text and Expressions without a session")
{
    const auto map =
        DisplayedTextMap::identity("ab[say=\"telephone\"]cd[/say]efghij", TextMarkup::ActiveText);
    REQUIRE(map.realized_length() == 10);
    const compiled::DialogueSpeakerExpressionCue calm{
        DialogueCueId::create("calm-cue").value(),
        {},
        CharacterExpressionId::create("neutral").value()};
    const compiled::DialogueSpeakerExpressionCue smile{
        DialogueCueId::create("smile-cue").value(),
        {},
        CharacterExpressionId::create("smile").value(),
        0.6};
    const compiled::DialogueSpeakerExpressionCue angry{
        DialogueCueId::create("angry-cue").value(),
        {},
        CharacterExpressionId::create("angry").value()};
    const compiled::DialogueSpeakerExpressionCue tail{DialogueCueId::create("tail-cue").value(),
                                                      {},
                                                      CharacterExpressionId::create("tail").value(),
                                                      0.4};
    const std::array cues{
        PlacedDialogueExpression{&calm, {DialogueCuePlacementKind::SpeakerExpression, 0}},
        PlacedDialogueExpression{&smile, {DialogueCuePlacementKind::SpeakerExpression, 3, 7}},
        PlacedDialogueExpression{&angry, {DialogueCuePlacementKind::SpeakerExpression, 8}}};
    const std::array markers{RevealTimingMarker{2000, 0}, RevealTimingMarker{3000, 5}};
    const std::array next_markers{RevealTimingMarker{250, 0}, RevealTimingMarker{550, 1}};
    const std::array next_cues{
        cues[0], cues[1], cues[2],
        PlacedDialogueExpression{&tail, {DialogueCuePlacementKind::SpeakerExpression, 9, 10}}};
    const DialogueSpeechVoice voice{4, 9, 5, markers};
    const auto sample = [&](double time_ms, DialogueSpeechRevealMode mode) {
        return evaluate_dialogue_speech(map, voice, cues, time_ms, mode);
    };
    using Mode = DialogueSpeechRevealMode;
    for (const auto mode : {Mode::Ordinary, Mode::Instant, Mode::ClickAhead}) {
        const auto first = sample(2400, mode);
        CHECK(first.revealed_graphemes == (mode == Mode::Ordinary ? 6 : 10));
        CHECK(first.baseline == (mode == Mode::Ordinary ? &calm : &angry));
        CHECK(first.span == &smile);
        REQUIRE(first.expression());
        CHECK(first.expression()->expression_weight == 0.6);
        const auto later = sample(3000, mode);
        CHECK(later.span == nullptr);
        CHECK(later.expression() == &angry);
        CHECK(sample(2000, mode).span == &smile);
        CHECK(sample(2400, mode).expression() == first.expression());
        const auto next =
            evaluate_dialogue_speech(map, {9, 10, 1, next_markers}, next_cues, 250, mode);
        CHECK(next.revealed_graphemes == (mode == Mode::Ordinary ? 9 : 10));
        CHECK(next.baseline == &angry);
        CHECK(next.expression() == &tail);
        const auto stale = evaluate_dialogue_speech(map, {4, 9, 4, markers}, cues, 2400, mode);
        CHECK(stale.revealed_graphemes == 0);
        CHECK(stale.expression() == nullptr);
    }
}

TEST_CASE("prepared speech survives a round trip and finds tracks by exact identity")
{
    const auto bytes = sample();
    const auto decoded = decode_prepared_speech(bytes);
    REQUIRE(decoded);
    const auto& speech = *decoded.value_if();
    CHECK(speech.duration_ms() == 1000);
    CHECK(speech.recording() == SpeechDigest{7, 8, 9});
    REQUIRE(speech.reveal_tracks().size() == 2);
    const auto* found = speech.find_reveal_track({"talk", "b", "voice", "en"});
    REQUIRE(found);
    CHECK(found->markers.size() == 5);
    CHECK_FALSE(speech.find_reveal_track({"talk", "b", "voice", "fr"}));
    CHECK(*encode_prepared_speech(speech).value_if() == bytes);
}

TEST_CASE("prepared speech rejects damaged containers")
{
    using Bytes = std::vector<std::byte>;
    struct Case {
        const char* name;
        std::function<void(Bytes&)> damage;
    };
    const std::vector<Case> cases{
        {"magic", [](Bytes& b) { put(b, 0, 0); }},
        {"version", [](Bytes& b) { put(b, 4, prepared_speech_version + 1); }},
        {"total size", [](Bytes& b) { put(b, 8, 1); }},
        {"no sections", [](Bytes& b) { put(b, 12, 0); }},
        {"too many sections", [](Bytes& b) { put(b, 12, 0xffffffffU); }},
        {"duration below the last marker", [](Bytes& b) { put(b, 16, 999); }},
        {"unknown section type", [](Bytes& b) { put(b, directory, 99); }},
        {"track count too small", [](Bytes& b) { put(b, directory + 4, 1); }},
        {"track count too large", [](Bytes& b) { put(b, directory + 4, 0xffffffffU); }},
        {"section offset", [](Bytes& b) { put(b, directory + 8, 0xfffffff0U); }},
        {"section length", [](Bytes& b) { put(b, directory + 12, 0xfffffff0U); }},
        {"identity length", [](Bytes& b) { put(b, payload, 0xffffffffU); }},
        {"trailing byte",
         [](Bytes& b) {
             b.push_back({});
             put(b, 8, static_cast<std::uint32_t>(b.size()));
         }},
        // The last marker is the final time and boundary pair.
        {"time goes back", [](Bytes& b) { put(b, b.size() - 8, 1); }},
        {"boundary past the text", [](Bytes& b) { put(b, b.size() - 4, 11); }},
        {"boundary goes back", [](Bytes& b) { put(b, b.size() - 4, 0); }},
    };
    for (const auto& test : cases) {
        CAPTURE(test.name);
        auto bytes = sample();
        test.damage(bytes);
        CHECK_FALSE(decode_prepared_speech(bytes));
    }
    const auto whole = sample();
    for (std::size_t size = 0; size < whole.size(); ++size)
        CHECK_FALSE(decode_prepared_speech(std::span(whole).first(size)));

    // Two tracks that differ only in the Line, made equal.
    auto duplicate = sample();
    std::size_t changed = 0;
    for (std::size_t index = payload; index + 5 <= duplicate.size(); ++index)
        if (duplicate[index] == std::byte{1} && duplicate[index + 4] == std::byte{'b'} &&
            duplicate[index + 1] == std::byte{}) {
            duplicate[index + 4] = std::byte{'a'};
            ++changed;
        }
    REQUIRE(changed == 1);
    CHECK_FALSE(decode_prepared_speech(duplicate));
}

TEST_CASE("prepared speech carries visemes with or without reveal timing")
{
    VisemeTrack visemes;
    visemes.append(0, std::array{VisemeWeight{Viseme::sil, 255}});
    visemes.append(300, std::array{VisemeWeight{Viseme::PP, 1}, VisemeWeight{Viseme::ou, 128}});
    visemes.append(1000, {});
    const auto encode = [&](std::vector<RevealTimingTrack> tracks) {
        auto speech = PreparedSpeech::create({7}, 1000, std::move(tracks), visemes);
        REQUIRE(speech);
        auto bytes = encode_prepared_speech(*speech.value_if());
        REQUIRE(bytes);
        const auto decoded = decode_prepared_speech(*bytes.value_if());
        REQUIRE(decoded);
        CHECK(*decoded.value_if() == *speech.value_if());
        return *bytes.value_if();
    };
    const auto both = encode({track("a", {{0, 0}, {1000, 10}})});
    const auto alone = encode({});

    // Times at 0, 10 and 22 bytes, each followed by a count and (viseme, weight) pairs.
    using Bytes = std::vector<std::byte>;
    const std::vector<std::pair<const char*, std::function<void(Bytes&)>>> cases{
        {"section type", [](Bytes& b) { put(b, directory, 3); }},
        {"wrong section type", [](Bytes& b) { put(b, directory, 1); }},
        {"keyframe count too small", [](Bytes& b) { put(b, directory + 4, 2); }},
        {"keyframe count too large", [](Bytes& b) { put(b, directory + 4, 0xffffffffU); }},
        {"section length", [](Bytes& b) { put(b, directory + 12, 29); }},
        {"weight count", [](Bytes& b) { put(b, payload + 4, 16); }},
        {"viseme outside the vocabulary", [](Bytes& b) { b.at(payload + 8) = std::byte{15}; }},
        {"zero weight", [](Bytes& b) { b.at(payload + 9) = std::byte{0}; }},
        {"visemes out of order", [](Bytes& b) { b.at(payload + 18) = std::byte{14}; }},
        {"repeated time", [](Bytes& b) { put(b, payload + 10, 0); }},
        {"time goes back", [](Bytes& b) { put(b, payload + 22, 299); }},
        {"past the recording", [](Bytes& b) { put(b, payload + 22, 1001); }},
    };
    for (const auto& [name, damage] : cases) {
        CAPTURE(name);
        auto bytes = alone;
        damage(bytes);
        CHECK_FALSE(decode_prepared_speech(bytes));
    }
    for (std::size_t size = 0; size < both.size(); ++size)
        CHECK_FALSE(decode_prepared_speech(std::span(both).first(size)));
    // Two sections of one type.
    auto repeated = both;
    put(repeated, directory + 16, 1);
    CHECK_FALSE(decode_prepared_speech(repeated));

    VisemeTrack full;
    for (std::uint32_t time = 0; time < viseme_track_max_keyframes; ++time)
        full.append(time, {});
    CHECK(PreparedSpeech::create({7}, 40000, {}, full));
    full.append(39000, {});
    CHECK_FALSE(PreparedSpeech::create({7}, 40000, {}, full));
}

TEST_CASE("reveal timing interpolates, holds and bursts between sparse markers")
{
    const std::vector<RevealTimingMarker> markers{{100, 1}, {200, 3}, {400, 3}, {400, 6}, {500, 7}};
    const std::vector<std::pair<double, double>> expected{
        {0, 1},     {100, 1}, {150, 2},   {175, 2.5}, {200, 3},
        {399.9, 3}, {400, 6}, {450, 6.5}, {500, 7},   {9000, 7}};
    for (const auto& [time_ms, grapheme] : expected) {
        CAPTURE(time_ms);
        CHECK(std::abs(reveal_timing_position(markers, time_ms) - grapheme) < 1e-9);
    }
}

TEST_CASE("prepared speech is found beside a packaged recording only")
{
    CHECK(prepared_speech_path_for_audio("project:/assets/.prepared-audio/hello.flac") ==
          "project:/assets/.prepared-audio/hello/speech.ntsp");
    CHECK(prepared_speech_path_for_audio("assets/.prepared-audio/hello.ogg") ==
          prepared_speech_path("hello"));
    CHECK_FALSE(prepared_speech_path_for_audio("project:/assets/audio/hello.ogg"));
    CHECK_FALSE(prepared_speech_path_for_audio("assets/.prepared-audio/a/b.ogg"));
    CHECK_FALSE(prepared_speech_path_for_audio("other:/assets/.prepared-audio/hello.ogg"));
}
