#include <noveltea/core/prepared_speech.hpp>

#include <catch2/catch_test_macros.hpp>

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
