#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/dialogue_cues.hpp"
#include "noveltea/core/prepared_speech.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/compiled_project_codec.hpp"

#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::script::test {
using namespace runtime_session_fixture;
namespace expression_span_tests {

using Json = jsoncons::json;

Json parse(std::string_view text) { return Json::parse(text); }

// Ten displayed characters, so a position of N is a reveal progress of N / 10.
Json program()
{
    return parse(R"json({"entryBlockId":"start","edges":[],"blocks":[
      {"id":"start","kind":"sequence","defaultSpeaker":{"kind":"character","id":"hero"},"segments":[
        {"id":"first","kind":"line","autosaveSafePoint":true,"effects":[],"logged":true,
         "showOnce":false,"speaker":null,
         "text":{"markup":"plain","source":{"kind":"inline","text":"ABCDEFGHIJ"}},
         "cues":[
           {"id":"angry-span","kind":"speaker-expression","expressionId":"angry","weight":0.5,
            "position":{"start":0,"end":4,"order":0},
            "fadeInMs":120,"fadeOutMs":240,"easing":"ease-in"},
           {"id":"happy-span","kind":"speaker-expression","expressionId":"happy",
            "position":{"start":4,"end":7,"order":0}},
           {"id":"sad-point","kind":"speaker-expression","expressionId":"sad",
            "position":{"start":5,"order":0}}]},
        {"id":"second","kind":"line","autosaveSafePoint":true,"effects":[],"cues":[],"logged":true,
         "showOnce":false,"speaker":null,
         "text":{"markup":"plain","source":{"kind":"inline","text":"next"}}}]},
      {"id":"aside","kind":"sequence","defaultSpeaker":{"kind":"character","id":"hero"},"segments":[
        {"id":"aside-line","kind":"line","autosaveSafePoint":false,"effects":[],"cues":[],
         "logged":true,"showOnce":false,"speaker":null,
         "text":{"markup":"plain","source":{"kind":"inline","text":"aside"}}},
        {"id":"aside-return","kind":"return-from-interrupt","position":"current-line"}]}]})json");
}

void amend_document(Json& document)
{
    for (auto& character : document["definitions"]["characters"].array_range()) {
        if (character["id"] != "hero")
            continue;
        for (const auto* id : {"angry", "happy", "sad"}) {
            auto expression = Json(character["expressions"][0]);
            expression["id"] = id;
            expression["profiles"][0]["layers"][0]["visual"]["image"]["id"] = id;
            character["expressions"].push_back(std::move(expression));
        }
    }
    const auto slot = [](std::string_view id, bool speaker_sync) {
        auto result = parse(R"({"initial":{"character":{"kind":"character","id":"hero"},
                "profileId":"stage","poseId":"default","expressionId":"neutral",
                "appearanceId":null,"position":"left","offset":{"x":0.0,"y":0.0},"scale":1.0,
                "visible":true}})");
        result["id"] = id;
        result["speakerSync"] = speaker_sync;
        return result;
    };
    auto& assets = document["resources"]["assets"];
    Json art;
    for (const auto& asset : assets.array_range())
        if (asset["id"] == "image-main")
            art = asset;
    art["aliases"] = Json::array();
    for (const auto* id : {"angry", "happy", "sad"}) {
        art["id"] = id;
        assets.push_back(art);
    }
    for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
        if (dialogue["id"] != "intro")
            continue;
        dialogue["program"] = program();
        dialogue["stageSlots"] = Json::array({slot("speaker", true), slot("portrait", false)});
        dialogue["mediaSlots"] = Json::array();
        dialogue["completion"] = Json::object({{"kind", "end"}});
        dialogue["interrupts"] = parse(R"([{"id":"press","payload":[],
                "sources":[{"kind":"dialogue-control"}],"routes":[
                {"id":"press-aside","effects":[],"canReturn":true,
                 "target":{"kind":"block","blockId":"aside"}}]}])");
    }
}

Fixture make_session() { return Fixture("dialogue-program.json", {}, amend_document); }

// Each Expression has its own art, so the picture on the slot's layer names what it shows.
std::vector<const core::Visual*> slot_layers(const core::RuntimePresentationSnapshot& snapshot,
                                             std::string_view slot)
{
    std::vector<const core::Visual*> result;
    REQUIRE(snapshot.stages);
    for (const auto& stage : snapshot.stages->stages)
        for (const auto& node : stage.nodes)
            if (node.key.address.terminal.size() == 2 &&
                node.key.address.terminal.front().text().ends_with(slot))
                for (const auto& attachment : node.attachments)
                    if (const auto* visual = std::get_if<core::Visual>(&attachment))
                        result.push_back(visual);
    return result;
}

const core::Visual& slot_layer(const FakePresentationRuntime& presentation,
                               std::string_view slot = "speaker")
{
    REQUIRE_FALSE(presentation.reconciled_snapshots.empty());
    const auto layers = slot_layers(presentation.reconciled_snapshots.back(), slot);
    REQUIRE(layers.size() == 1);
    return *layers.front();
}

std::string art(const core::Visual& visual)
{
    const auto image = std::get<core::compiled::ImageVisual>(*visual.source).image.text();
    return image == "image-main" ? "neutral" : std::string(image);
}

std::string shown(const FakePresentationRuntime& presentation)
{
    return art(slot_layer(presentation));
}

const core::DialogueFrame& frame(const TypedRuntimeSession& session)
{
    const auto& stack = session.presentation_state().flow_stack();
    REQUIRE_FALSE(stack.empty());
    const auto* result = std::get_if<core::DialogueFrame>(&stack.back());
    REQUIRE(result);
    return *result;
}

std::string durable(const TypedRuntimeSession& session)
{
    return std::string(frame(session).stage_slots.front().value->expression_id.text());
}

void reveal(TypedRuntimeSession& session, double progress, bool skipping = false)
{
    const auto& current = frame(session);
    REQUIRE(dispatch_settled(session,
                             core::AdvanceDialogueRevealInput{current.frame_id, current.dialogue,
                                                              *current.position.segment, progress,
                                                              skipping})
                .diagnostics.empty());
}

TEST_CASE("Expression fades require a span", "[dialogue][expression-span][codec]")
{
    auto document = load_document("dialogue-program.json");
    amend_document(document);
    REQUIRE(core::decode_compiled_project(document, "expression-spans.json"));
    const auto rejects = [&](std::size_t cue, std::string_view field, Json value) {
        auto changed = document;
        for (auto& dialogue : changed["definitions"]["dialogues"].array_range())
            if (dialogue["id"] == "intro")
                dialogue["program"]["blocks"][0]["segments"][0]["cues"][cue][std::string(field)] =
                    std::move(value);
        return !core::decode_compiled_project(changed, "expression-spans.json");
    };
    CHECK(rejects(2, "fadeInMs", 100));
    CHECK(rejects(2, "easing", "ease-in"));
    CHECK(rejects(0, "fadeOutMs", -1));
    CHECK(rejects(0, "fadeOutMs", 10001));
    CHECK(rejects(0, "easing", "bounce"));
    CHECK_FALSE(rejects(1, "fadeOutMs", 10000));
}

TEST_CASE("Expression spans follow the reveal above a changing durable Expression",
          "[dialogue][expression-span]")
{
    auto fixture = make_session();
    auto& session = *fixture.session;
    REQUIRE(dispatch_settled(session, core::StartRuntimeInput{}).diagnostics.empty());

    // Text-only reveal has no clock, so the position alone decides what shows.
    CHECK(shown(fixture.presentation) == "angry");
    CHECK(art(slot_layer(fixture.presentation, "portrait")) == "neutral");
    CHECK(durable(session) == "neutral");
    const auto& channel = slot_layer(fixture.presentation).expression_channel;
    REQUIRE(channel);
    REQUIRE(channel->span);
    CHECK(channel->span->cue.text() == "angry-span");
    CHECK(channel->span->fade.in_ms == 120);
    CHECK(channel->span->fade.out_ms == 240);
    CHECK(channel->span->fade.easing == core::compiled::TransitionEasing::EaseIn);

    CHECK_FALSE(slot_layer(fixture.presentation, "portrait").expression_channel);

    reveal(session, 0.3);
    CHECK(shown(fixture.presentation) == "angry");
    // The end is exclusive, and the next span takes over in the same publication.
    const auto before = fixture.presentation.reconciled_snapshots.size();
    reveal(session, 0.4);
    CHECK(shown(fixture.presentation) == "happy");
    for (auto index = before; index < fixture.presentation.reconciled_snapshots.size(); ++index)
        for (const auto* layer :
             slot_layers(fixture.presentation.reconciled_snapshots[index], "speaker"))
            CHECK(art(*layer) != "neutral");

    reveal(session, 0.6);
    CHECK(durable(session) == "sad");
    CHECK(shown(fixture.presentation) == "happy");
    reveal(session, 0.7);
    CHECK(shown(fixture.presentation) == "sad");
    REQUIRE(slot_layer(fixture.presentation).expression_channel);
    CHECK_FALSE(slot_layer(fixture.presentation).expression_channel->span);
}

TEST_CASE("Leaving a Line removes its Expression span and Rollback derives it again",
          "[dialogue][expression-span][rollback]")
{
    auto fixture = make_session();
    auto& session = *fixture.session;
    REQUIRE(dispatch_settled(session, core::StartRuntimeInput{}).diagnostics.empty());
    reveal(session, 0.2);
    REQUIRE(shown(fixture.presentation) == "angry");

    SECTION("a Line Interrupt")
    {
        REQUIRE(dispatch_settled(session,
                                 core::DialogueInterruptInput{
                                     make_id<core::DialogueInterruptIdTag>("press"), {}})
                    .diagnostics.empty());
        REQUIRE(frame(session).position.segment->text() == "aside-line");
        CHECK(shown(fixture.presentation) == "neutral");
    }
    SECTION("Semantic Skip")
    {
        reveal(session, 1.0, true);
        CHECK(shown(fixture.presentation) == "sad");
        CHECK(
            std::ranges::any_of(fixture.presentation.reconciled_snapshots,
                                [](const auto& snapshot) { return snapshot.snap_audio_filters; }));
    }
    SECTION("advancing, then Rollback")
    {
        reveal(session, 1.0);
        REQUIRE(dispatch_settled(session, core::ContinueInput{}).diagnostics.empty());
        REQUIRE(frame(session).position.segment->text() == "second");
        CHECK(shown(fixture.presentation) == "sad");

        ScriptRuntime scripts;
        REQUIRE(scripts.initialize({&fixture.sources}));
        prepare_project_scripts(scripts, fixture.project);
        RecordingScriptPort port{scripts};
        FakePresentationRuntime presentation;
        const auto& history = session.checkpoint_service().rollback_history();
        REQUIRE(history.backward_target(1));
        auto restored = session.prepare_rollback_candidate(1, port, presentation, fixture.saves);
        REQUIRE(restored);
        REQUIRE(restored.value()->publish_initial_state().diagnostics.empty());
        REQUIRE(frame(*restored.value()).position.segment->text() == "first");
        CHECK(durable(*restored.value()) == "neutral");
        CHECK(shown(presentation) == "angry");
    }
}

TEST_CASE("Load derives the Expression span from the saved reveal position",
          "[dialogue][expression-span][save]")
{
    auto fixture = make_session();
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    reveal(*fixture.session, 0.6);
    const auto slot = core::TypedSaveSlotId::quicksave();
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{slot}).diagnostics.empty());
    fixture.presentation.reconciled_snapshots.clear();
    commit_load_candidate(fixture, slot);

    const auto progress = frame(*fixture.session).position.reveal_progress;
    CAPTURE(progress);
    CHECK(shown(fixture.presentation) == (progress < 0.4 ? "angry" : "happy"));
    reveal(*fixture.session, 0.65);
    CHECK(shown(fixture.presentation) == "happy");
    CHECK(durable(*fixture.session) == "sad");
    reveal(*fixture.session, 0.7);
    CHECK(shown(fixture.presentation) == "sad");
}

namespace {
// The Line with two recordings, [0, 6) and [6, 10), and a disposable sound under the first.
void amend_voiced_document(Json& document)
{
    amend_document(document);
    for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
        if (dialogue["id"] != "intro")
            continue;
        auto& cues = dialogue["program"]["blocks"][0]["segments"][0]["cues"];
        const auto voice = [](std::string_view id, int start, int end) {
            auto cue = parse(R"({"kind":"voice","asset":{"kind":"asset","id":"audio-voice"},
                "pausePolicy":"gameplay","gain":1.0,"pan":0.0,"waitForCompletion":false,
                "speechSync":true,"skipBehavior":"stop"})");
            cue["id"] = id;
            cue["position"] = Json::object({{"start", start}, {"end", end}, {"order", 0}});
            return cue;
        };
        auto sound = parse(R"({"id":"sound","kind":"sound-effect","position":{"start":3,"order":0},
            "asset":{"kind":"asset","id":"audio-voice"},"pausePolicy":"gameplay","gain":0.5,
            "pan":0.0,"waitForCompletion":false,"causality":"disposable","synchronized":false,
            "skipBehavior":"suppress"})");
        Json ordered = Json::array();
        ordered.push_back(voice("voice-a", 0, 6));
        cues[0]["position"]["order"] = 1;
        ordered.push_back(cues[0]);
        ordered.push_back(sound);
        ordered.push_back(cues[1]);
        ordered.push_back(cues[2]);
        ordered.push_back(voice("voice-b", 6, 10));
        cues = std::move(ordered);
    }
}

core::PreparedSpeech prepared_timing()
{
    std::vector<core::RevealTimingTrack> tracks;
    // Held at 2 from 200 to 400 ms, then a burst to 4 and a steady end.
    tracks.push_back({{"intro", "first", "voice-a", "en"},
                      {},
                      {},
                      6,
                      {{0, 0}, {200, 2}, {400, 2}, {400, 4}, {600, 6}}});
    tracks.push_back({{"intro", "first", "voice-b", "en"}, {}, {}, 3, {{0, 0}, {300, 3}}});
    return core::PreparedSpeech::create({}, 1000, std::move(tracks)).value();
}

std::optional<core::LineVoicePosition> sample(const TypedRuntimeSession& session, double time_ms,
                                              std::string_view locale = "en")
{
    const auto voice = session.active_synchronized_line_voice();
    REQUIRE(voice);
    return core::sample_line_voice(session.compiled_project(), session.presentation_state(), locale,
                                   voice->cue_id, voice->next_cue_id, voice->operation,
                                   prepared_timing(), time_ms);
}

std::size_t started(const FakePresentationRuntime& presentation,
                    core::compiled::AudioPurpose purpose)
{
    return static_cast<std::size_t>(
        std::ranges::count_if(presentation.audio_operations, [&](const auto& operation) {
            return operation.purpose == purpose &&
                   operation.action == core::compiled::AudioAction::Play;
        }));
}

void perform(TypedRuntimeSession& session, std::optional<core::LineVoicePosition> position)
{
    session.set_line_voice_position(std::move(position));
    REQUIRE(dispatch_settled(session, core::AdvanceTimeInput{}).diagnostics.empty());
}
} // namespace

TEST_CASE("A live Voice maps to its Line through matching timing only", "[dialogue][voice-reveal]")
{
    Fixture fixture("dialogue-program.json", {}, amend_voiced_document);
    auto& session = *fixture.session;
    REQUIRE(dispatch_settled(session, core::StartRuntimeInput{}).diagnostics.empty());
    reveal(session, 0.0);

    for (const auto& [time_ms, progress] : std::vector<std::pair<double, double>>{{0, 0},
                                                                                  {100, 0.1},
                                                                                  {150, 0.15},
                                                                                  {300, 0.2},
                                                                                  {399, 0.2},
                                                                                  {400, 0.4},
                                                                                  {500, 0.5},
                                                                                  {9000, 0.6}}) {
        const auto position = sample(session, time_ms);
        REQUIRE(position);
        CHECK(position->position == Catch::Approx(progress));
        CHECK(position->begin == 0.0);
        CHECK(position->end == Catch::Approx(0.6));
        CHECK(position->end_ms == 600);
        CHECK_FALSE(position->next_begin);
    }
    CHECK_FALSE(sample(session, 100, "fr"));

    // Click-ahead queues the second recording, although Skip would drop it.
    const auto& current = frame(session);
    REQUIRE(dispatch_settled(session,
                             core::AdvanceDialogueRevealInput{current.frame_id, current.dialogue,
                                                              *current.position.segment, 1.0, true,
                                                              0, true})
                .diagnostics.empty());
    CHECK(started(fixture.presentation, core::compiled::AudioPurpose::Voice) == 1);
    CHECK(started(fixture.presentation, core::compiled::AudioPurpose::SoundEffect) == 0);
    CHECK(sample(session, 100)->next_begin == 0.6);
    const auto first = session.active_synchronized_line_voice()->operation;
    REQUIRE(session.dispatch(core::AcknowledgeAudioTerminationInput{first}).diagnostics.empty());
    CHECK(started(fixture.presentation, core::compiled::AudioPurpose::Voice) == 2);
    // Its track times three characters, but the span holds four.
    CHECK_FALSE(sample(session, 100));
}

TEST_CASE("Expression spans follow the Voice after click-ahead above the latest baseline",
          "[dialogue][expression-span][voice-reveal]")
{
    Fixture fixture("dialogue-program.json", {}, amend_voiced_document);
    auto& session = *fixture.session;
    REQUIRE(dispatch_settled(session, core::StartRuntimeInput{}).diagnostics.empty());
    reveal(session, 0.0);
    perform(session, sample(session, 100));
    CHECK(shown(fixture.presentation) == "angry");

    reveal(session, 1.0);
    CHECK(durable(session) == "sad");
    CHECK(shown(fixture.presentation) == "angry");
    const auto published = fixture.presentation.reconciled_snapshots.size();
    perform(session, sample(session, 200));
    CHECK(fixture.presentation.reconciled_snapshots.size() == published); // same face
    perform(session, sample(session, 500));
    CHECK(shown(fixture.presentation) == "happy");
    perform(session, sample(session, 100)); // backward seek
    CHECK(shown(fixture.presentation) == "angry");
    CHECK(frame(session).position.reveal_progress == 1.0);

    SECTION("the playhead or timing is gone") { perform(session, std::nullopt); }
    SECTION("the recording ended")
    {
        const auto voice = session.active_synchronized_line_voice()->operation;
        REQUIRE(
            session.dispatch(core::AcknowledgeAudioTerminationInput{voice}).diagnostics.empty());
        REQUIRE(dispatch_settled(session, core::AdvanceTimeInput{}).diagnostics.empty());
    }
    SECTION("Replay starts")
    {
        const auto voice = sample(session, 100);
        REQUIRE(
            session
                .dispatch(core::ReplayPlaybackInput{std::vector<core::RecordedAudioSeekReceipt>{}})
                .diagnostics.empty());
        perform(session, voice);
    }
    CHECK(shown(fixture.presentation) == "sad");
}

TEST_CASE("Replayed reveal progress reproduces a Voice-driven Line under other tick rates",
          "[dialogue][voice-reveal][replay]")
{
    struct Outcome {
        std::vector<core::compiled::AudioPurpose> audio;
        std::string expression;
        std::size_t next_cue = 0;
        double progress = 0;
        bool operator==(const Outcome&) const = default;
    };
    std::vector<core::RuntimeInputMessage> recorded;
    const auto play = [&](bool replay, int ticks) {
        Fixture fixture("dialogue-program.json", {}, amend_voiced_document);
        auto& session = *fixture.session;
        if (replay)
            REQUIRE(session
                        .dispatch(core::ReplayPlaybackInput{
                            std::vector<core::RecordedAudioSeekReceipt>{}})
                        .diagnostics.empty());
        REQUIRE(dispatch_settled(session, core::StartRuntimeInput{}).diagnostics.empty());
        const auto& current = frame(session);
        if (!replay) {
            const auto step = [&](double progress, bool catch_up) {
                recorded.emplace_back(core::AdvanceDialogueRevealInput{
                    current.frame_id, current.dialogue, *current.position.segment, progress,
                    catch_up, 0, catch_up});
            };
            step(0.0, false);
            step(0.2, false);
            step(0.5, true); // a forward seek missed the sound at 0.3
            step(0.6, false);
        }
        for (const auto& input : recorded) {
            REQUIRE(dispatch_settled(session, input).diagnostics.empty());
            for (int tick = 0; tick < ticks; ++tick) {
                // The live device of a Replay runs elsewhere and must not matter.
                if (session.active_synchronized_line_voice())
                    session.set_line_voice_position(sample(session, 37.0 * tick));
                REQUIRE(dispatch_settled(session, core::AdvanceTimeInput{std::chrono::microseconds{
                                                      48000 / ticks}})
                            .diagnostics.empty());
            }
        }
        Outcome outcome;
        for (const auto& operation : fixture.presentation.audio_operations)
            outcome.audio.push_back(operation.purpose);
        outcome.expression = durable(session);
        outcome.next_cue = frame(session).position.next_cue;
        outcome.progress = frame(session).position.reveal_progress;
        if (replay)
            CHECK(shown(fixture.presentation) == "happy");
        return outcome;
    };
    const auto live = play(false, 3);
    CHECK(live.audio == std::vector{core::compiled::AudioPurpose::Voice});
    CHECK(live.expression == "sad");
    CHECK(play(true, 1) == live);
    CHECK(play(true, 16) == live);
}
} // namespace expression_span_tests
} // namespace noveltea::script::test
