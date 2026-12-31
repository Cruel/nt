#include "native_cli_test_catalog.hpp"
#include <noveltea/core/json_access.hpp>

#include <iostream>
#include <stdexcept>

namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

Json lower(const Json& steps, const Json& final_expectations = Json::array())
{
    const Json project = Json::object(
        {{"tests",
          Json::object(
              {{"probe", Json::object({{"data", Json::object({{"steps", steps},
                                                              {"finalExpectations",
                                                               final_expectations}})}})}})}});
    const auto catalog = noveltea::cli::lower_test_catalog(project, Json::array());
    require(catalog.at("schema") == "noveltea.runtime-test-catalog", "Wrong catalog schema.");
    return catalog.at("entries").at(0);
}

void certify()
{
    const auto audio = json_access::parse(R"json([
      {"enabled":true,"input":"set-text-locale","setTextLocale":{"locale":"fr"},"expectations":[
        {"id":"filter","type":"expect-audio-filter","operator":"eq","audioFilter":{
          "target":{"kind":"instance","instanceOwner":{"kind":"session"},"instanceId":"radio"},
          "absent":false,"filterKind":"low-pass","cutoffHz":800,"order":4,"wet":0.5,
          "declaringOwner":{"kind":"scene","scene":"opening"}}},
        {"id":"audio","type":"expect-desired-audio","operator":"eq","desiredAudio":{
          "instanceId":"background-music","absent":false,"asset":"track","purpose":"music",
          "loopRange":{"startMs":125,"endMs":1500}}}
      ]}
    ])json")
                           .value();
    const auto audio_entry = lower(audio);
    require(audio_entry.at("status") == "runnable", "Audio Test blocked.");
    const auto& audio_step = audio_entry.at("spec").at("steps").at(0);
    require(audio_step.at("input") == Json::object({{"type", "set-text-locale"}, {"locale", "fr"}}),
            "Text locale input lost.");
    const auto expected_audio = json_access::parse(R"json([
      {"id":"filter","type":"expect-audio-filter","operator":"eq",
       "target":{"kind":"instance","instanceOwner":{"kind":"session"},"instanceId":"radio"},
       "absent":false,"filterKind":"low-pass","cutoffHz":800,"order":4,"wet":0.5,
       "declaringOwner":{"kind":"scene","scene":"opening"}},
      {"id":"audio","type":"expect-desired-audio","operator":"eq",
       "instanceId":"background-music","absent":false,"asset":"track","purpose":"music",
       "loopRange":{"startMs":125,"endMs":1500}}
    ])json")
                                    .value();
    require(audio_step.at("expectations") == expected_audio, "Audio observations changed.");

    const auto loop = json_access::parse(R"json([
      {"enabled":true,"input":"set-profile-state","setProfileState":{
        "unlocks":["ending"],"properties":{"count":2},
        "seen":[{"kind":"scene-choice","recordId":"opening","stepId":"second-choice","optionId":"yes"}]},
        "expectations":[{"id":"seen","type":"expect-seen","operator":"eq","seenContent":{
          "target":{"kind":"scene-choice","recordId":"opening","stepId":"second-choice","optionId":"yes"},
          "seen":true}}]},
      {"enabled":true,"input":"rollback","rollback":{"steps":2,"clamp":true}},
      {"enabled":true,"input":"quick-save"},
      {"enabled":true,"input":"set-voice-locale","setVoiceLocale":{"locale":null}}
    ])json")
                          .value();
    const auto loop_entry = lower(loop);
    require(loop_entry.at("status") == "runnable", "Player loop Test blocked.");
    const auto& loop_steps = loop_entry.at("spec").at("steps");
    const auto expected_loop = json_access::parse(R"json([
      {"type":"set-profile-state","unlocks":["ending"],"properties":{"count":2},
       "seen":[{"kind":"scene-choice","recordId":"opening","stepId":"second-choice","optionId":"yes"}]},
      {"type":"rollback","steps":2,"clamp":true},
      {"type":"quick-save"},
      {"type":"set-voice-locale","locale":null}
    ])json")
                                   .value();
    for (std::size_t i = 0; i < expected_loop.size(); ++i)
        require(loop_steps.at(i).at("input") == expected_loop.at(i), "Player loop input changed.");
    require(
        loop_steps.at(0).at("expectations").at(0) ==
            json_access::parse(R"json({"id":"seen","type":"expect-seen","operator":"eq","seen":true,
                  "target":{"kind":"scene-choice","recordId":"opening","stepId":"second-choice","optionId":"yes"}})json")
                .value(),
        "Composite Scene choice identity changed.");

    const auto spatial = json_access::parse(R"json([
      {"enabled":true,"input":"primary-activate","verifyClickable":true,
       "subjectAction":{"subject":{"kind":"interactable","interactable":{"$ref":{
         "registry":"interactableInstances","id":"door"}}}},
       "expectations":[{"id":"spatial","type":"spatial-clickable","operator":"present",
         "spatialClickable":{"targetKind":"interactable","targetId":"door","roomId":"",
                             "allowInconclusive":true}}]}
    ])json")
                             .value();
    const auto spatial_entry = lower(spatial);
    require(spatial_entry.at("status") == "runnable", "Spatial Test blocked.");
    require(spatial_entry.at("spec").at("steps").at(0) ==
                json_access::parse(R"json({"index":0,"verifyClickable":true,
                  "input":{"type":"primary-activate","subject":{"kind":"interactable","id":"door"}},
                  "expectations":[{"id":"spatial","type":"spatial-clickable","operator":"present",
                    "targetKind":"interactable","targetId":"door","roomId":"","allowInconclusive":true}]})json")
                    .value(),
            "Spatial pre-action or expectation projection changed.");

    const auto activity = json_access::parse(R"json([
      {"enabled":true,"input":"stage-activity-outcome","stageActivityOutcome":{
        "outcome":"done","payload":{"count":2},
        "expectInputs":{"count":2,"image":{"$ref":{"collection":"assets","id":"probe-image"}}}}},
      {"enabled":true,"input":"stage-activity-outcome","stageActivityOutcome":{
        "outcome":"done","expectInputs":{}}}
    ])json")
                              .value();
    const auto activity_entry = lower(activity);
    require(activity_entry.at("status") == "runnable", "Stage activity Test blocked.");
    const auto& activity_steps = activity_entry.at("spec").at("steps");
    require(activity_steps.at(0).at("input") ==
                json_access::parse(R"json({"type":"stage-activity-outcome","outcome":"done",
                  "payload":{"count":2},"expectInputs":{"count":2,
                    "image":{"kind":"asset","id":"probe-image"}}})json")
                    .value(),
            "Stage activity input map projection changed.");
    require(activity_steps.at(1).at("input").at("expectInputs") == Json::object(),
            "Empty Stage activity input map changed.");

    const auto dialogue_entry = lower(json_access::parse(R"json([
      {"enabled":true,"input":"line-interrupt","lineInterrupt":{
        "interruptId":"present","payload":{"item":"key"}}},
      {"enabled":true,"input":"statement-navigation","statementNavigation":{
        "direction":"previous"}}
    ])json")
                                          .value());
    require(dialogue_entry.at("status") == "runnable", "Dialogue navigation Test blocked.");
    const auto& dialogue_steps = dialogue_entry.at("spec").at("steps");
    require(dialogue_steps.at(0).at("input") ==
                    json_access::parse(R"json({"type":"line-interrupt","interrupt":"present",
                      "payload":{"item":"key"}})json")
                        .value() &&
                dialogue_steps.at(1).at("input") ==
                    json_access::parse(
                        R"json({"type":"statement-navigation","direction":"previous"})json")
                        .value(),
            "Dialogue navigation input projection changed.");
}
} // namespace

int main()
{
    try {
        certify();
        std::cout << "Native Test catalog projection certified.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
