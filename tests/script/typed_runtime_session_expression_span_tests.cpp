#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/session_state.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/compiled_project_codec.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

namespace {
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
} // namespace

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
} // namespace noveltea::script::test
