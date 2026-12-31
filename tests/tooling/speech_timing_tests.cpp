#include "room_session.hpp"
#include "source_authority.hpp"
#include "speech_semantics.hpp"
#include "speech_timing_generator.hpp"

#include <catch2/catch_test_macros.hpp>

#include <jsoncons/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

using namespace noveltea::authoring;
using Json = jsoncons::ojson;

namespace {

const std::string recording = "xxh3-128:" + std::string(32, 'a');
const std::string other_recording = "xxh3-128:" + std::string(32, 'b');

// One Dialogue with one voiced Line. The French locale has its own recording and text.
struct Fixture {
    std::string text = "Hello there, friend.";
    std::string markup = "active-text";
    std::string french = "Bonjour mon ami.";
    std::string cue = R"("position":{"start":0,"order":0},"gain":1,"pan":0)";
    std::string sync;
    bool french_voice = true;

    [[nodiscard]] SpeechProject project() const
    {
        const std::string message = "message-hello";
        auto localization = Json::parse(R"({
            "sourceLocale":"en","defaultLocale":"en","audioLocales":["ja"],
            "locales":{"en":{"supported":true,"parentLocale":null},
                       "en-GB":{"supported":true,"parentLocale":"en"},
                       "fr":{"supported":true,"parentLocale":null}},
            "structuredMessageIds":{},"messages":{},"translations":{"fr":{}},"assets":{"fr":{}}})");
        Json entry =
            Json::parse(R"({"dialogueCues":[{"id":"voice","position":{"start":0,"order":0}}]})");
        entry["text"] = french;
        localization["translations"]["fr"][message] = entry;
        if (french_voice)
            localization["assets"]["fr"]["hello"] =
                Json::parse(R"({"asset":{"$ref":{"collection":"assets","id":"hello-fr"}}})");
        Json dialogue = Json::parse(
            R"({"id":"talk","data":{"blocks":[{"id":"start","type":"sequence","segments":[
                {"id":"line","type":"line","text":{"source":{"kind":"localized","key":"hello"}},
                 "cues":[{"id":"voice","kind":"voice",
                          "asset":{"$ref":{"collection":"assets","id":"hello"}},)" +
            cue + sync + "}]}]}]}}");
        dialogue["data"]["blocks"][0]["segments"][0]["text"]["markup"] = markup;
        Json named = Json::parse(R"({"kind":"named","key":"hello"})");
        named["source"] = text;
        localization["messages"][message] = named;
        std::string record;
        dialogue.dump(record);
        return SpeechProject(
            localization.to_string(), [record](std::string_view family, std::string_view id) {
                return family == "dialogues" && id == "talk" ? std::optional(record) : std::nullopt;
            });
    }
};

SpeechRealization realize(const Fixture& fixture, const std::string& locale = "en")
{
    auto project = fixture.project();
    std::string error;
    auto result = project.realize(project.voice_cues("talk").at(0), locale, error);
    INFO(error);
    REQUIRE(result);
    return *result;
}

SpeechSidecar sidecar(const Fixture& fixture, const std::string& locale = "en")
{
    const auto text = realize(fixture, locale);
    return {{recording, 1000},
            {{{"talk", "line", "voice", locale},
              text.display_fingerprint,
              text.spoken_fingerprint,
              {{0, 0}, {900, 12}}}}};
}

SpeechTrackState state(const Fixture& fixture, const SpeechSidecar& timing,
                       const std::string& current_recording = recording)
{
    auto project = fixture.project();
    return project.inspect("hello", timing, timing.tracks.at(0), current_recording).state;
}

std::vector<std::string> codes(const Fixture& fixture,
                               const std::vector<std::pair<std::string, SpeechSidecar>>& files,
                               bool* accepted = nullptr)
{
    SpeechValidationInput input;
    for (const auto& [asset, value] : files) {
        input.sidecars.push_back({asset, canonical_speech_sidecar(value)});
        input.declared_assets.insert(asset);
    }
    input.dialogues.insert("talk");
    input.recording_fingerprint = [](const std::string&) { return recording; };
    auto project = fixture.project();
    const auto result = validate_project_speech(project, input);
    if (accepted)
        *accepted = result.accepted;
    std::vector<std::string> found;
    for (const auto& issue : result.diagnostics)
        found.push_back(issue.code);
    return found;
}

SpeechRealization plain(std::string text)
{
    Fixture fixture;
    fixture.text = std::move(text);
    fixture.markup = "plain";
    return realize(fixture);
}

// Loud from 200 to 900 ms and from 1400 to 2000 ms.
SpeechAudio two_phrases()
{
    SpeechAudio audio{16000, std::vector<float>(16000 * 5 / 2, 0.0F)};
    for (std::size_t index = 0; index < audio.samples.size(); ++index) {
        const auto ms = index / 16;
        if ((ms >= 200 && ms < 900) || (ms >= 1400 && ms < 2000))
            audio.samples[index] = 0.4F * std::sin(static_cast<float>(index) * 2.0F *
                                                   std::numbers::pi_v<float> * 180.0F / 16000.0F);
    }
    return audio;
}

} // namespace

TEST_CASE("speech timing goes stale only when the recording, text or pronunciation changes")
{
    const Fixture original{.text = R"~(Hello [say="hero"]H.R.[/say], friend.)~"};
    const auto timing = sidecar(original);
    struct Case {
        const char* name;
        std::function<void(Fixture&)> edit;
        SpeechTrackState expected;
    };
    const std::vector<Case> cases{
        {"nothing", [](Fixture&) {}, SpeechTrackState::Current},
        {"formatting",
         [](Fixture& f) { f.text = R"~([b]Hello[/b] [say="hero"]H.R.[/say], [i]friend[/i].)~"; },
         SpeechTrackState::Current},
        {"point commands",
         [](Fixture& f) { f.text = R"~(Hello [pause 2s][say="hero"]H.R.[/say], friend.)~"; },
         SpeechTrackState::Current},
        {"mix",
         [](Fixture& f) { f.cue = R"("position":{"start":0,"order":3},"gain":0.2,"pan":-1)"; },
         SpeechTrackState::Current},
        {"displayed words",
         [](Fixture& f) { f.text = R"~(Hello [say="hero"]H.R.[/say], friends.)~"; },
         SpeechTrackState::TextChanged},
        {"pronunciation",
         [](Fixture& f) { f.text = R"~(Hello [say="heroine"]H.R.[/say], friend.)~"; },
         SpeechTrackState::PronunciationChanged},
        {"span",
         [](Fixture& f) { f.cue = R"("position":{"start":0,"end":5,"order":0},"gain":1,"pan":0)"; },
         SpeechTrackState::TextChanged},
    };
    for (const auto& test : cases) {
        CAPTURE(test.name);
        auto edited = original;
        test.edit(edited);
        CHECK(state(edited, timing) == test.expected);
    }
    CHECK(state(original, timing, other_recording) == SpeechTrackState::RecordingChanged);

    auto broken = timing;
    broken.tracks[0].key.line = "removed";
    CHECK(state(original, broken) == SpeechTrackState::BrokenReference);
    auto outside = timing;
    outside.tracks[0].markers[1].grapheme = 500;
    CHECK(state(original, outside) == SpeechTrackState::OutOfRange);
}

TEST_CASE("Voice sync policy requires timing for intended language pairs only")
{
    using Codes = std::vector<std::string>;
    const Fixture automatic;
    Fixture required;
    required.sync = R"(,"revealSync":{"policy":"required"})";
    auto stale = sidecar(required);
    stale.tracks[0].display_fingerprint = other_recording;
    bool accepted = false;

    CHECK(codes(automatic, {}, &accepted) == Codes{});
    CHECK(codes(automatic, {{"hello", stale}}, &accepted) == Codes{"speech.track.stale"});
    CHECK(accepted);

    CHECK(codes(required, {}, &accepted) ==
          Codes{"speech.required.missing", "speech.required.missing"});
    CHECK_FALSE(accepted);
    CHECK(codes(required, {{"hello", sidecar(required)}, {"hello-fr", sidecar(required, "fr")}},
                &accepted) == Codes{});
    CHECK(accepted);
    CHECK(codes(required, {{"hello", stale}, {"hello-fr", sidecar(required, "fr")}}, &accepted) ==
          Codes{"speech.track.stale", "speech.required.stale"});
    CHECK_FALSE(accepted);

    // French text over the English recording is a pair of languages nobody asked to time.
    required.french_voice = false;
    CHECK(codes(required, {{"hello", sidecar(required)}}) == Codes{});
    required.sync =
        R"(,"revealSync":{"policy":"required","languagePairs":[{"voiceLocale":"en","textLocale":"fr"}]})";
    CHECK(codes(required, {{"hello", sidecar(required)}}) == Codes{"speech.required.missing"});
    required.sync =
        R"(,"revealSync":{"policy":"auto","languagePairs":[{"voiceLocale":"xx","textLocale":"fr"}]})";
    CHECK(codes(required, {}) == Codes{"speech.required.locale"});
}

TEST_CASE("a hard stop inside a timed Voice is a warning")
{
    using Codes = std::vector<std::string>;
    Fixture fixture;
    const auto check = [&](std::string text) {
        fixture.text = std::move(text);
        bool accepted = false;
        const auto found = codes(fixture, {{"hello", sidecar(fixture)}}, &accepted);
        CHECK(accepted);
        return found;
    };
    for (const auto* text : {"Hello [wait]there, friend.", "Hello [pause 1s lock]there, friend.",
                             "Hello [page]there, friend.", "Hello [page 2s]there, friend."})
        CHECK(check(text) == Codes{"speech.voice.hard_stop"});
    CHECK(check("Hello [pause 1s]there, friend.[wait]") == Codes{});
    fixture.sync = R"(,"revealSync":{"policy":"off"})";
    CHECK(check("Hello [wait]there, friend.") == Codes{});
}

TEST_CASE("prepared speech holds current tracks for the packaged locales")
{
    Fixture fixture;
    auto timing = sidecar(fixture);
    const auto prepare = [&](const SpeechSidecar& value, std::vector<std::string> locales) {
        auto project = fixture.project();
        return prepare_speech(project, "hello", value, recording, locales);
    };
    // British English inherits the English text, so it gets the same track.
    const auto prepared = prepare(timing, {"en", "en-GB", "fr"});
    REQUIRE(prepared.speech);
    REQUIRE(prepared.speech->reveal_tracks().size() == 2);
    CHECK(prepared.speech->find_reveal_track({"talk", "line", "voice", "en-GB"}));
    CHECK(prepared.speech->recording() == speech_digest(recording));
    CHECK_FALSE(prepare(timing, {"fr"}).speech);

    auto stale = timing;
    stale.tracks[0].display_fingerprint = other_recording;
    const auto omitted = prepare(stale, {"en"});
    CHECK_FALSE(omitted.speech);
    REQUIRE(omitted.diagnostics.size() == 1);
    CHECK(omitted.diagnostics[0].severity == "warning");

    fixture.sync = R"(,"revealSync":{"policy":"off"})";
    CHECK_FALSE(prepare(timing, {"en"}).speech);
}

TEST_CASE("Speech Sidecars are strict JSON")
{
    auto text = canonical_speech_sidecar(sidecar({}));
    CHECK(parse_speech_sidecar(text).sidecar);
    CHECK(parse_speech_sidecar(text).sidecar == sidecar({}));
    CHECK_FALSE(
        parse_speech_sidecar("recording: {durationMs: 1}\nrevealTimingTracks: []\n").sidecar);
    CHECK_FALSE(parse_speech_sidecar("// note\n" + text).sidecar);
    CHECK_FALSE(parse_speech_sidecar(text + "{}").sidecar);
    CHECK_FALSE(parse_speech_sidecar("").sidecar);
    auto duplicate = sidecar({});
    duplicate.tracks.push_back(SpeechTrack(duplicate.tracks[0]));
    CHECK_FALSE(parse_speech_sidecar(canonical_speech_sidecar(duplicate)).sidecar);
    auto backwards = sidecar({});
    backwards.tracks[0].markers[0].time_ms = 950;
    CHECK_FALSE(parse_speech_sidecar(canonical_speech_sidecar(backwards)).sidecar);
}

namespace {

SpeechVisemeKeyframe keyframe(std::uint32_t time_ms, noveltea::core::Viseme viseme, double weight,
                              bool locked = false)
{
    SpeechVisemeKeyframe result{time_ms, {}, locked};
    result.weights[static_cast<std::size_t>(viseme)] = weight;
    return result;
}

} // namespace

TEST_CASE("a Viseme Track depends on the recording and never on the text")
{
    using noveltea::core::Viseme;
    Fixture fixture;
    auto value = sidecar(fixture);
    value.visemes =
        SpeechVisemeTrack{"manual",
                          std::nullopt,
                          {keyframe(0, Viseme::sil, 1), keyframe(400, Viseme::aa, 0.5, true),
                           keyframe(1000, Viseme::PP, 0.001)}};
    const auto parsed = parse_speech_sidecar(canonical_speech_sidecar(value));
    REQUIRE(parsed.sidecar);
    CHECK(parsed.sidecar == value);

    const auto prepare = [&](const SpeechSidecar& timing, const std::string& actual) {
        auto project = fixture.project();
        return prepare_speech(project, "hello", timing, actual, {"en"});
    };
    fixture.text = "Other words.";
    CHECK(codes(fixture, {{"hello", value}}) == std::vector<std::string>{"speech.track.stale"});
    const auto prepared = prepare(value, recording);
    REQUIRE(prepared.speech);
    CHECK(prepared.speech->reveal_tracks().empty());
    REQUIRE(prepared.speech->viseme_track());
    const auto& visemes = *prepared.speech->viseme_track();
    CHECK(visemes.keyframes.size() == 3);
    // 0.5 rounds to the nearest step, and a weight below half a step disappears.
    CHECK(visemes.weights ==
          std::vector<noveltea::core::VisemeWeight>{{Viseme::sil, 255}, {Viseme::aa, 128}});

    const auto stale = prepare(value, other_recording);
    CHECK_FALSE(stale.speech);
    REQUIRE(stale.diagnostics.size() == 2);
    CHECK(stale.diagnostics[1].code == "speech.visemes.stale");
    CHECK(stale.diagnostics[1].severity == "warning");
}

TEST_CASE("a new recording keeps every track and marks the former ones stale")
{
    using noveltea::core::Viseme;
    Fixture fixture;
    const auto original = sidecar(fixture);
    auto value = original;
    REQUIRE(rebase_speech_recording(value, {other_recording, 500}));
    REQUIRE(value.tracks.size() == 1);
    CHECK(value.tracks[0].recording == SpeechRecording{recording, 1000});
    CHECK(value.tracks[0].markers == original.tracks[0].markers);
    value.visemes = SpeechVisemeTrack{"manual", std::nullopt, {keyframe(0, Viseme::sil, 1)}};
    // The old markers lie past the end of the new recording, and the file is still valid.
    CHECK(parse_speech_sidecar(canonical_speech_sidecar(value)).sidecar == value);
    CHECK(state(fixture, value, other_recording) == SpeechTrackState::RecordingChanged);
    CHECK(current_viseme_track(value, other_recording));

    // The former recording comes back, measured slightly shorter.
    REQUIRE(rebase_speech_recording(value, {recording, 990}));
    CHECK(value.recording == SpeechRecording{recording, 1000});
    CHECK(value.tracks == original.tracks);
    CHECK(state(fixture, value) == SpeechTrackState::Current);
    CHECK_FALSE(current_viseme_track(value, recording));
    CHECK_FALSE(rebase_speech_recording(value, {recording, 800}));
}

TEST_CASE("a malformed Viseme Track is rejected")
{
    const auto parse = [](const std::string& keyframes, const std::string& extra = {}) {
        return parse_speech_sidecar(
                   R"({"recording":{"fingerprint":")" + recording +
                   R"(","durationMs":1000},"revealTimingTracks":[],"visemeTrack":{)" + extra +
                   R"("generator":"x","keyframes":[)" + keyframes + "]}}")
            .sidecar.has_value();
    };
    CHECK(parse(R"({"timeMs":0,"weights":{}},{"timeMs":1000,"weights":{"aa":0.000001,"PP":1}})"));
    for (const std::string bad : {
             "",
             R"({"timeMs":1001,"weights":{}})",
             R"({"timeMs":-1,"weights":{}})",
             R"({"timeMs":0.5,"weights":{}})",
             R"({"timeMs":5,"weights":{}},{"timeMs":5,"weights":{}})",
             R"({"timeMs":5,"weights":{}},{"timeMs":4,"weights":{}})",
             R"({"timeMs":0,"weights":{"aa":0}})",
             R"({"timeMs":0,"weights":{"aa":1.01}})",
             R"({"timeMs":0,"weights":{"AA":1}})",
             R"({"timeMs":0,"weights":{},"locked":false})",
         }) {
        CAPTURE(bad);
        CHECK_FALSE(parse(bad));
    }
    const auto own = [](const std::string& fingerprint) {
        return R"("recording":{"fingerprint":")" + fingerprint + R"(","durationMs":2000},)";
    };
    CHECK(parse(R"({"timeMs":1500,"weights":{}})", own(other_recording)));
    CHECK_FALSE(parse(R"({"timeMs":500,"weights":{}})", own(recording)));

    std::string many;
    for (int time = 0; time <= 32768; ++time)
        many += (time ? "," : "") + (R"({"timeMs":)" + std::to_string(time)) + R"(,"weights":{}})";
    CHECK_FALSE(parse(many, own(other_recording)));
}

TEST_CASE("the draft generator follows speech, silence and every script without a model")
{
    const auto generator = make_energy_speech_timing_generator();
    const auto audio = two_phrases();
    CHECK(audio.duration_ms() == 2500);
    const std::vector<std::string> texts{
        "Hello there, my friend.",
        // Japanese and Thai, which put no spaces between words.
        "\xe3\x81\x93\xe3\x82\x93\xe3\x81\xab\xe3\x81\xa1\xe3\x81\xaf\xe3\x80\x81"
        "\xe5\x8f\x8b\xe9\x81\x94\xe3\x81\xae\xe7\x9a\x86\xe3\x81\x95\xe3\x82\x93\xe3\x80\x82",
        "\xe0\xb8\xaa\xe0\xb8\xa7\xe0\xb8\xb1\xe0\xb8\xaa\xe0\xb8\x94\xe0\xb8\xb5"
        "\xe0\xb8\x84\xe0\xb8\xa3\xe0\xb8\xb1\xe0\xb8\x9a\xe0\xb9\x80\xe0\xb8\x9e"
        "\xe0\xb8\xb7\xe0\xb9\x88\xe0\xb8\xad\xe0\xb8\x99",
    };
    const auto check = [&](const std::vector<SpeechTimingMarker>& markers,
                           const SpeechRealization& text) {
        REQUIRE(markers.size() >= 3);
        for (std::size_t index = 1; index < markers.size(); ++index) {
            CHECK(markers[index - 1].time_ms <= markers[index].time_ms);
            CHECK(markers[index - 1].grapheme <= markers[index].grapheme);
        }
        CHECK(markers.front().time_ms >= 150);
        CHECK(markers.back().time_ms <= 2100);
        CHECK(markers.back().grapheme == text.units.size());
    };
    for (const auto& source : texts) {
        CAPTURE(source);
        const auto text = plain(source);
        const auto markers = generator->generate({audio, text, 0, {}});
        check(markers, text);
        CHECK(markers == generator->generate({audio, text, 0, {}}));
    }

    const auto text = plain(texts[0]);
    const std::vector<SpeechTimingMarker> locked{{700, 12, true}, {1500, 13, true}};
    const auto partial = generator->generate({audio, text, 0, locked});
    check(partial, text);
    for (const auto& marker : locked)
        CHECK(std::ranges::find(partial, marker) != partial.end());

    // A `[say]` phrase is timed by how it sounds, but shows its own letters.
    const auto alias =
        realize({.text = R"~(Ask [say="a very long pronunciation"]Dr.[/say] Lee now.)~"});
    const auto spoken = generator->generate({audio, alias, 0, {}});
    check(spoken, alias);
    for (const auto& marker : spoken)
        CHECK_FALSE((marker.grapheme > 4 && marker.grapheme < 7));

    const SpeechAudio silence{16000, std::vector<float>(16000, 0.0F)};
    CHECK(generator->generate({silence, text, 0, {}}).empty());
}

namespace {

// A copied Project with one voiced Dialogue and no timing yet.
struct ProjectFixture {
    std::filesystem::path root;
    std::string recording_fingerprint;

    ProjectFixture()
    {
        static int serial = 0;
        root = std::filesystem::temp_directory_path() /
               ("noveltea-speech-session-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                std::to_string(++serial));
        std::filesystem::copy(NOVELTEA_SPEECH_TEST_PROJECT, root,
                              std::filesystem::copy_options::recursive);
        write("assets/audio/hello.wav", "not decoded by validation");
        recording_fingerprint = exact_source_revision(read("assets/audio/hello.wav"));
        write("records/assets/hello.yaml", R"(id: hello
label: Hello
data:
  kind: audio
  source: {type: project-file, path: assets/audio/hello.wav}
  mimeType: audio/wav
  extension: .wav
  byteSize: 25
  imageMetadata: null
)");
        write("records/dialogues/talk.yaml", R"(id: talk
label: Talk
data:
  displayName: Talk
  entryBlockId: start
  blocks:
    - id: start
      type: sequence
      label: Start
      segments:
        - id: line
          type: line
          text: {text: "Hello there.", markup: active-text}
          cues:
            - {id: voice, kind: voice, asset: hello, position: {start: 0, order: 0}, pausePolicy: owner, gain: 1, pan: 0, skipBehavior: stop}
)");
    }
    ~ProjectFixture()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
    ProjectFixture(const ProjectFixture&) = delete;
    ProjectFixture& operator=(const ProjectFixture&) = delete;

    void write(const std::string& path, std::string_view bytes) const
    {
        std::filesystem::create_directories((root / path).parent_path());
        std::ofstream(root / path, std::ios::binary) << bytes;
    }
    [[nodiscard]] std::string read(const std::string& path) const
    {
        std::ifstream input(root / path, std::ios::binary);
        return {std::istreambuf_iterator<char>(input), {}};
    }
    [[nodiscard]] bool exists(const std::string& path) const
    {
        return std::filesystem::exists(root / path);
    }
    [[nodiscard]] std::unique_ptr<ProjectSession> open() const
    {
        std::string error;
        auto session = ProjectSession::open_editor(root, error);
        INFO(error);
        REQUIRE(session);
        return session;
    }
    [[nodiscard]] Json sidecar(int first_marker_ms = 100) const
    {
        SpeechSidecar value{recording_fingerprint, 2000, {}};
        value.tracks.push_back(
            {{"talk", "line", "voice", "en"},
             "xxh3-128:" + std::string(32, '1'),
             "xxh3-128:" + std::string(32, '2'),
             {{static_cast<std::uint32_t>(first_marker_ms), 0, true}, {900, 6, false}}});
        return Json::parse(canonical_speech_sidecar(value));
    }
};

RoomSessionResult apply(ProjectSession& session, std::vector<RoomPatch> patches)
{
    auto result = session.patch(session.working_revision(), patches);
    INFO(result.error);
    REQUIRE(result.accepted);
    return result;
}

RoomSessionResult save(ProjectSession& session, const std::vector<std::string>& units)
{
    const auto paths = session.resolve_save_units(units);
    std::vector<std::string> owners;
    std::map<std::string, std::vector<std::string>> selected;
    for (const auto& [owner, fields] : paths)
        if (session.record_snapshot(owner) || session.deleted_record_revision(owner)) {
            owners.push_back(owner);
            selected.emplace(owner, fields);
        }
    return session.save_owners(session.working_revision(), owners, false,
                               TransactionDecision::KeepComments, selected);
}

bool dirty(const ProjectSession& session, const std::string& owner)
{
    const auto record = session.record_snapshot(owner);
    return record && record->dirty;
}

using Op = RoomPatch::Operation;

} // namespace

TEST_CASE("a Speech Sidecar is its own Save unit in an open Project")
{
    const ProjectFixture project;
    auto session = project.open();
    const auto asset_before = project.read("records/assets/hello.yaml");

    // The first sidecar and its Asset declaration reach the disk together.
    apply(*session, {{Op::Add, "/speech/hello", project.sidecar().to_string()},
                     {Op::Add, "/assets/hello/data/speechSidecar", "true"}});
    REQUIRE(dirty(*session, "speech/hello"));
    REQUIRE_FALSE(project.exists("speech/hello.json"));
    const auto created = save(*session, {"speech:hello", "record:assets:hello"});
    INFO(created.error);
    REQUIRE(created.accepted);
    REQUIRE(project.read("speech/hello.json") ==
            canonical_speech_sidecar(*parse_speech_sidecar(project.sidecar().to_string()).sidecar));
    REQUIRE(project.read("records/assets/hello.yaml") != asset_before);
    REQUIRE_FALSE(session->snapshot().dirty);

    // Saving timing leaves an unrelated edit of the same Asset unsaved, and the reverse.
    apply(*session, {{Op::Replace, "/assets/hello/label", "\"Greeting\""},
                     {Op::Replace, "/speech/hello/revealTimingTracks",
                      project.sidecar(150).at("revealTimingTracks").to_string()}});
    const auto asset_saved = project.read("records/assets/hello.yaml");
    const auto timing = save(*session, {"speech:hello"});
    INFO(timing.error);
    REQUIRE(timing.accepted);
    REQUIRE(Json::parse(project.read("speech/hello.json")) == project.sidecar(150));
    REQUIRE(project.read("records/assets/hello.yaml") == asset_saved);
    REQUIRE(dirty(*session, "assets/hello"));
    REQUIRE_FALSE(dirty(*session, "speech/hello"));

    // Timing that breaks the contract stays as working content but cannot be saved.
    const auto saved = project.read("speech/hello.json");
    apply(*session, {{Op::Replace, "/speech/hello/recording/durationMs", "0"}});
    REQUIRE_FALSE(save(*session, {"speech:hello"}).accepted);
    REQUIRE(project.read("speech/hello.json") == saved);
    REQUIRE_FALSE(
        session->patch(session->working_revision(), {{Op::Replace, "/speech/hello", "[]"}})
            .accepted);
}

TEST_CASE("renaming an Audio Asset and its Speech Sidecar is one reversible change")
{
    const ProjectFixture project;
    project.write("speech/hello.json", project.sidecar().to_string());
    auto asset = project.read("records/assets/hello.yaml");
    project.write("records/assets/hello.yaml", asset + "  speechSidecar: true\n");
    auto session = project.open();
    REQUIRE(session->inspect_record("assets/hello").accepted);
    auto renamed = Json::parse(session->record_snapshot("assets/hello")->source_json);
    const auto original = renamed;
    renamed["id"] = "greeting";
    const auto cue = std::string("/dialogues/talk/data/blocks/0/segments/0/cues/0/asset");
    const auto move = [&](const std::string& from, const std::string& to, const Json& record) {
        const auto sidecar = Json::parse(project.read("speech/" + from + ".json"));
        apply(*session,
              {{Op::Remove, "/speech/" + from, ""},
               {Op::Add, "/speech/" + to, sidecar.to_string()},
               {Op::Remove, "/assets/" + from, ""},
               {Op::Add, "/assets/" + to, record.to_string()},
               {Op::Replace, cue, R"({"$ref":{"collection":"assets","id":")" + to + R"("}})"}});
        const auto result =
            save(*session, {"speech:" + from, "speech:" + to, "record:assets:" + from,
                            "record:assets:" + to, "record:dialogues:talk"});
        INFO(result.error);
        REQUIRE(result.accepted);
        REQUIRE_FALSE(project.exists("speech/" + from + ".json"));
        REQUIRE(Json::parse(project.read("speech/" + to + ".json")) == project.sidecar());
        REQUIRE_FALSE(session->snapshot().dirty);
    };
    move("hello", "greeting", renamed);
    move("greeting", "hello", original);
}

TEST_CASE("Speech Sidecar conflicts and recovery cover the whole recording")
{
    const ProjectFixture project;
    project.write("speech/hello.json", project.sidecar().to_string());
    auto session = project.open();
    const auto edited = project.sidecar(150).at("revealTimingTracks").to_string();
    apply(*session, {{Op::Replace, "/speech/hello/revealTimingTracks", edited}});
    const auto working = *session->record_snapshot("speech/hello");

    // A different field changed on disk, but it describes the same recording.
    auto external = project.sidecar();
    external["recording"]["durationMs"] = 3000;
    project.write("speech/hello.json", external.to_string());
    (void)session->observe_sources();
    REQUIRE(session->reconcile_owner("speech/hello").accepted);
    REQUIRE(session->record_snapshot("speech/hello")->conflicting_paths ==
            std::vector<std::string>{"/"});
    REQUIRE_FALSE(save(*session, {"speech:hello"}).accepted);
    REQUIRE(Json::parse(project.read("speech/hello.json")) == external);
    REQUIRE(session->use_disk(session->working_revision(), "speech/hello").accepted);
    REQUIRE(Json::parse(session->record_snapshot("speech/hello")->source_json) == external);

    // The recovery evidence of a crashed editor restores the edit on the unchanged file.
    project.write("speech/hello.json", project.sidecar().to_string());
    auto reopened = project.open();
    const auto recovered = reopened->recover_owner(reopened->working_revision(), "speech/hello",
                                                   working.disk_source_revision,
                                                   working.baseline_json, working.source_json);
    INFO(recovered.error);
    REQUIRE(recovered.accepted);
    REQUIRE(dirty(*reopened, "speech/hello"));
    const auto saved = save(*reopened, {"speech:hello"});
    INFO(saved.error);
    REQUIRE(saved.accepted);
    REQUIRE(Json::parse(project.read("speech/hello.json")) == project.sidecar(150));
}

TEST_CASE("the editor document carries saved and unsaved timing")
{
    const ProjectFixture project;
    project.write("speech/hello.json", project.sidecar().to_string());
    project.write("speech/broken.json", "{");
    auto session = project.open();
    const auto document = [&](bool editor) {
        const auto prepared = session->prepare_complete_working(session->working_revision(), {},
                                                                false, false, editor);
        INFO(prepared.error);
        REQUIRE(prepared.accepted);
        return Json::parse(prepared.complete_project_json);
    };
    REQUIRE_FALSE(document(true).at("speech").contains("broken"));
    apply(*session, {{Op::Replace, "/speech/hello/revealTimingTracks",
                      project.sidecar(150).at("revealTimingTracks").to_string()}});
    REQUIRE(document(true).at("speech").at("hello") == project.sidecar(150));
    REQUIRE_FALSE(document(false).contains("speech"));
}
