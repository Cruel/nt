#include "../support/json_catch_string_makers.hpp"
#include "tooling_native.hpp"

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/editor_runtime_protocol.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>

namespace {

jsoncons::json load_minimal_compiled_project()
{
    const auto path = std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                      "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream stream(path);
    REQUIRE(stream.good());
    return noveltea::core::json_access::parse(stream).value();
}

class ScopedEnvironmentVariable final {
public:
    ScopedEnvironmentVariable(const char* name, const std::string& value) : m_name(name)
    {
        if (const char* previous = std::getenv(name))
            m_previous = previous;
#if defined(_WIN32)
        REQUIRE(_putenv_s(name, value.c_str()) == 0);
#else
        REQUIRE(setenv(name, value.c_str(), 1) == 0);
#endif
    }

    ~ScopedEnvironmentVariable()
    {
#if defined(_WIN32)
        (void)_putenv_s(m_name.c_str(), m_previous ? m_previous->c_str() : "");
#else
        if (m_previous)
            (void)setenv(m_name.c_str(), m_previous->c_str(), 1);
        else
            (void)unsetenv(m_name.c_str());
#endif
    }

private:
    std::string m_name;
    std::optional<std::string> m_previous;
};

std::string engine_worker_for_test()
{
    const auto* configured = std::getenv("NOVELTEA_ENGINE_WORKER");
    return configured && *configured ? configured : NOVELTEA_TEST_ENGINE_WORKER;
}

class ProjectRootFixture final {
public:
    ProjectRootFixture()
        : m_root(std::filesystem::temp_directory_path() /
                 ("noveltea-playback-project-" +
                  std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
        std::filesystem::create_directories(m_root / "scripts");
        std::ofstream script(m_root / "scripts" / "bootstrap.lua", std::ios::binary);
        REQUIRE(script.good());
        script << "return {}\n";
        REQUIRE(script.good());
    }

    ~ProjectRootFixture()
    {
        std::error_code error;
        std::filesystem::remove_all(m_root, error);
    }

    [[nodiscard]] const std::filesystem::path& root() const noexcept { return m_root; }

private:
    std::filesystem::path m_root;
};

void write_test_audio(const std::filesystem::path& path, std::uint32_t frame_count)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    REQUIRE(out.good());
    const auto write_uint = [&](std::uint32_t value, int byte_count) {
        for (int i = 0; i < byte_count; ++i)
            out.put(static_cast<char>((value >> (8 * i)) & 0xff));
    };
    const auto data_size = frame_count * 2;
    out.write("RIFF", 4);
    write_uint(36 + data_size, 4);
    out.write("WAVEfmt ", 8);
    write_uint(16, 4);
    write_uint(1, 2);
    write_uint(1, 2);
    write_uint(8000, 4);
    write_uint(16000, 4);
    write_uint(2, 2);
    write_uint(16, 2);
    out.write("data", 4);
    write_uint(data_size, 4);
    const std::string samples(data_size, '\0');
    out.write(samples.data(), static_cast<std::streamsize>(samples.size()));
    REQUIRE(out.good());
}

jsoncons::json run_playback_steps(jsoncons::json project, jsoncons::json steps,
                                  jsoncons::json final_expectations = jsoncons::json::array(),
                                  const std::filesystem::path& fixture_root = {})
{
    ProjectRootFixture project_root;
    const jsoncons::json request = jsoncons::json::object({
        {"project", std::move(project)},
        {"projectRoot", (fixture_root.empty() ? project_root.root() : fixture_root).string()},
        {"spec", jsoncons::json::object({{"schema", "noveltea.editor.playback"},
                                         {"version", 1},
                                         {"id", "expectations"},
                                         {"steps", std::move(steps)},
                                         {"finalExpectations", std::move(final_expectations)}})},
    });
    const auto result =
        noveltea::tooling::run_headless_test(noveltea::core::json_access::dump(request));
    INFO(result.response_json);
    REQUIRE(result.exit_code == 0);
    const auto response = noveltea::core::json_access::parse(result.response_json).value();

    INFO(noveltea::core::json_access::dump(response));
    REQUIRE(noveltea::core::json_access::value_or(response, "ok", false));
    REQUIRE(response.contains("report"));
    return response["report"];
}

jsoncons::json run_playback(jsoncons::json step_expectations,
                            jsoncons::json final_expectations = jsoncons::json::array())
{
    return run_playback_steps(
        load_minimal_compiled_project(),
        jsoncons::json::array({jsoncons::json::object(
            {{"index", 0},
             {"input", jsoncons::json::object({{"type", "advance-time"}, {"microseconds", 0}})},
             {"expectations", std::move(step_expectations)}})}),
        std::move(final_expectations));
}

} // namespace

TEST_CASE("audio playback protocol rejects malformed assertion operands", "[audio-expectations]")
{
    using noveltea::core::editor::decode_editor_playback;
    const auto invalid = noveltea::core::json_access::parse(R"json([
      {"id":"bad","type":"expect-audio-filter","operator":"eq",
       "target":{"kind":"bus","purpose":"ui-sound"},"filterKind":"any","absent":true},
      {"id":"bad","type":"expect-audio-filter","operator":"eq",
       "target":{"kind":"bus","purpose":"music"},"filterKind":"any","absent":false},
      {"id":"bad","type":"expect-audio-filter","operator":"eq",
       "target":{"kind":"bus","purpose":"music"},"filterKind":"low-pass","absent":true,"wet":1},
      {"id":"bad","type":"expect-audio-filter","operator":"eq",
       "target":{"kind":"instance","instanceId":"radio"},"filterKind":"any","absent":true},
      {"id":"bad","type":"expect-desired-audio","operator":"eq",
       "instanceId":"radio","absent":true},
      {"id":"bad","type":"expect-desired-audio","operator":"eq",
       "instanceId":"background-music","absent":false,"asset":"track","purpose":"music",
       "loopRange":{"startMs":100,"endMs":100}},
      {"id":"bad","type":"expect-desired-audio","operator":"eq",
       "instanceId":"background-music","absent":true,"asset":"track"}
    ])json")
                             .value();
    for (const auto& expectation : (invalid).array_range()) {
        INFO(noveltea::core::json_access::dump(expectation));
        const jsoncons::json spec =
            jsoncons::json::object({{"schema", "noveltea.editor.playback"},
                                    {"version", 1},
                                    {"id", "invalid"},
                                    {"steps", jsoncons::json::array()},
                                    {"finalExpectations", jsoncons::json::array({expectation})}});
        CHECK_FALSE(decode_editor_playback(spec));
    }
}

TEST_CASE("headless audio expectations observe absent filters and desired loops",
          "[audio-expectations]")
{
    const auto expectations = noveltea::core::json_access::parse(R"json([
        {"id":"no-filter","type":"expect-audio-filter","operator":"eq",
         "target":{"kind":"bus","purpose":"music"},"filterKind":"any","absent":true},
        {"id":"no-loop","type":"expect-desired-audio","operator":"eq",
         "instanceOwner":{"kind":"session"},"instanceId":"radio","absent":true},
        {"id":"missing-filter","type":"expect-audio-filter","operator":"eq",
         "target":{"kind":"bus","purpose":"music"},"filterKind":"low-pass",
         "absent":false,"cutoffHz":500,"order":2,"wet":1},
        {"id":"missing-loop","type":"expect-desired-audio","operator":"eq",
         "instanceId":"background-music","absent":false,"asset":"music","purpose":"music"}
    ])json")
                                  .value();
    const auto report = run_playback(expectations);
    const auto& results = report["steps"][0]["expectations"];
    REQUIRE(results.size() == 4);
    CHECK(results[0]["passed"] == true);
    CHECK(results[1]["passed"] == true);
    CHECK(results[2]["passed"] == false);
    CHECK(results[2]["details"]["actual"].is_null());
    CHECK(results[3]["passed"] == false);
    CHECK(results[3]["details"]["actual"].is_null());
}

TEST_CASE("headless audio expectations resolve owner-qualified loops and localized markers",
          "[audio-expectations]")
{
    ProjectRootFixture fixture;
    // The base declaration fits its 2 s PCM asset. The localized declaration
    // exceeds its 1 ms variant's duration; headless playback does not decode it.
    write_test_audio(fixture.root() / "assets/base.wav", 16000);
    write_test_audio(fixture.root() / "assets/localized.wav", 8);
    auto project = load_minimal_compiled_project();
    project["flowPrediction"] = nullptr;
    auto locale = jsoncons::json(project["localization"]["locales"][0]);
    locale["locale"] = "fr";
    locale["displayName"] = "French";
    locale["nativeName"] = "French";
    locale["parentLocale"] = "en";
    project["localization"]["locales"].push_back(locale);
    auto catalog = jsoncons::json(project["localization"]["catalogs"][0]);
    catalog["locale"] = "fr";
    project["localization"]["catalogs"].push_back(catalog);
    project["resources"]["assets"] = noveltea::core::json_access::parse(R"json([
      {"id":"radio","kind":"audio","path":"assets/base.wav","aliases":[],
       "audioLoop":{"startMs":125,"endMs":1500},
       "localized":[{"locale":"fr","state":"variant","asset":{"kind":"asset","id":"radio-fr"}}]},
      {"id":"radio-fr","kind":"audio","path":"assets/localized.wav","aliases":[],
       "audioLoop":{"startMs":250,"endMs":2500}}
    ])json")
                                         .value();
    project["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}});
    auto event = [](jsoncons::json instruction) {
        return jsoncons::json(jsoncons::json::object(
            {{"id", instruction["id"]},
             {"timeline",
              jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
             {"completionDependencies", jsoncons::json::array()},
             {"instruction", std::move(instruction)}}));
    };
    auto loop = noveltea::core::json_access::parse(R"json({
      "id":"session-loop","kind":"audio-cue","action":"play","purpose":"ambience",
      "lifetime":"desired-loop","owner":"runtime-session","instanceId":"radio",
      "replacementGroup":null,"asset":{"kind":"asset","id":"radio"},"fadeMs":0,
      "gain":1.0,"pan":0.0,"spatialBinding":null,"pausePolicy":"gameplay","causality":"causal",
      "synchronized":false,"skipBehavior":"stop","waitForCompletion":false
    })json")
                    .value();
    auto scoped = loop;
    scoped["id"] = "scene-loop";
    scoped["owner"] = "invocation";
    scoped["loopRange"] = "full";
    auto filter = noveltea::core::json_access::parse(R"json({
      "id":"session-filter","kind":"audio-filter","owner":"runtime-session","action":"upsert",
      "target":{"kind":"bus","purpose":"ambience"},"filterKind":"low-pass",
      "params":{"cutoffHz":800,"order":2,"wet":1},"fadeMs":0
    })json")
                      .value();
    auto overlay = filter;
    overlay["id"] = "scene-filter";
    overlay["owner"] = "invocation";
    overlay["params"]["cutoffHz"] = 400;
    const auto hold = noveltea::core::json_access::parse(R"json({
      "id":"hold","kind":"show-text","speaker":null,"autosaveSafePoint":false,"wait":"input",
      "text":{"markup":"plain","source":{"kind":"inline","text":"Hold"}}
    })json")
                          .value();
    auto clear = overlay;
    clear["id"] = "clear-filter";
    clear["action"] = "remove";
    clear["params"] = nullptr;
    auto hold2 = hold;
    hold2["id"] = "hold-again";
    auto scene = noveltea::core::json_access::parse(R"json({
      "id":"opening","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
      "inputs":[],"outcomes":[],"stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
      "program":{"events":[]},"terminal":{"kind":"complete-game"}
    })json")
                     .value();
    for (const auto& instruction : {loop, scoped, filter, overlay, hold, clear, hold2})
        scene["program"]["events"].push_back(event(instruction));
    project["definitions"]["scenes"] = jsoncons::json::array({scene});
    auto expectations = noveltea::core::json_access::parse(R"json([
      {"id":"winner","type":"expect-audio-filter","operator":"eq",
       "target":{"kind":"bus","purpose":"ambience"},"filterKind":"low-pass","absent":false,
       "cutoffHz":400,"order":2,"wet":1,"declaringOwner":{"kind":"scene","scene":"opening"}},
      {"id":"session","type":"expect-desired-audio","operator":"eq",
       "instanceOwner":{"kind":"session"},"instanceId":"radio","absent":false,
       "asset":"radio","purpose":"ambience","loopRange":{"startMs":125,"endMs":1500}},
      {"id":"scene","type":"expect-desired-audio","operator":"eq",
       "instanceOwner":{"kind":"scene","scene":"opening"},"instanceId":"radio","absent":false,
       "asset":"radio","purpose":"ambience","loopRange":"full"}
    ])json")
                            .value();
    auto localized = expectations;
    localized[1]["loopRange"] = jsoncons::json::object({{"startMs", 250}, {"endMs", 2500}});
    auto fallback = localized;
    fallback[0]["cutoffHz"] = 800;
    fallback[0]["declaringOwner"] = jsoncons::json::object({{"kind", "session"}});
    auto wrong = localized;
    wrong[0]["cutoffHz"] = 999;
    wrong[1]["loopRange"] = "full";
    jsoncons::json steps = jsoncons::json::array();
    auto step = [&](jsoncons::json input, const jsoncons::json& expected) {
        steps.push_back(jsoncons::json::object(
            {{"index", steps.size()}, {"input", std::move(input)}, {"expectations", expected}}));
    };
    step(jsoncons::json::object({{"type", "advance-time"}, {"microseconds", 0}}), expectations);
    step(jsoncons::json::object({{"type", "set-text-locale"}, {"locale", "fr"}}), localized);
    step(jsoncons::json::object({{"type", "quick-save"}}), localized);
    step(jsoncons::json::object({{"type", "continue"}}), fallback);
    step(jsoncons::json::object({{"type", "quick-load"}}), localized);
    step(jsoncons::json::object({{"type", "advance-time"}, {"microseconds", 0}}), wrong);
    const auto report = run_playback_steps(project, steps, localized, fixture.root());
    INFO(noveltea::core::json_access::dump(report));
    REQUIRE(report["steps"].size() == steps.size());
    for (std::size_t i = 0; i < 5; ++i) {
        CHECK(report["steps"][i]["handled"] == true);
        for (const auto& result : (report["steps"][i]["expectations"]).array_range())
            CHECK(result["passed"] == true);
    }
    const auto& mismatch = report["steps"][5]["expectations"];
    CHECK(mismatch[0]["passed"] == false);
    CHECK(mismatch[0]["details"]["parameterDiff"]["cutoffHz"]["actual"] == 400);
    CHECK(mismatch[1]["passed"] == false);
    CHECK(mismatch[1]["details"]["actual"]["physicalAsset"] == "radio-fr");
    CHECK(mismatch[1]["details"]["actual"]["loopRange"] == localized[1]["loopRange"]);
    CHECK(mismatch[1]["details"]["locale"] == "fr");
}

TEST_CASE("headless audio filter expectations follow foreground owner precedence and teardown",
          "[audio-expectations]")
{
    ProjectRootFixture fixture;
    write_test_audio(fixture.root() / "assets/radio.wav", 8000);
    auto project = load_minimal_compiled_project();
    project["flowPrediction"] = nullptr;
    project["resources"]["assets"] = noveltea::core::json_access::parse(R"json([
      {"id":"radio","kind":"audio","path":"assets/radio.wav","aliases":[]}
    ])json")
                                         .value();
    project["settings"]["rollback"] = jsoncons::json::object({{"enabled", true}});
    auto& rooms = project["definitions"]["rooms"];
    auto hall = (rooms).at(0);
    hall["id"] = "hall";
    project["roomStageMounts"]["hall"] = jsoncons::json::array();
    (rooms).at(0)["exits"] = noveltea::core::json_access::parse(R"json([{
      "id":"north","direction":"north","condition":{"kind":"always"},
      "label":{"markup":"plain","source":{"kind":"inline","text":"North"}},
      "onRejected":[],"target":{"kind":"room","id":"hall"},"transition":null
    }])json")
                                 .value();
    (rooms).at(0)["lifecycle"]["afterEnter"] = jsoncons::json::array(
        {jsoncons::json::object({{"id", "seed"}, {"kind", "run-lua"}, {"source", R"lua(
            local bus = {kind='bus', purpose='ambience'}
            assert(audio.set_filter(bus, {kind='low-pass', cutoff_hz=1000}, {owner='session'}))
            assert(audio.set_filter(bus, {kind='low-pass', cutoff_hz=800}, {owner='room', room='start'}))
            assert(audio.set_filter(bus, {kind='low-pass', cutoff_hz=600}, {owner='current-room'}))
            assert(audio.set_loop('radio', 'radio', 'ambience', {owner='session'}))
            assert(audio.set_loop('radio', 'radio', 'ambience', {owner='room', room='start'}))
            assert(audio.set_loop('radio', 'radio', 'ambience', {owner='current-room'}))
            assert(audio.set_filter('radio', {kind='high-pass', cutoff_hz=80, order=4}, {owner='session'}))
            assert(audio.set_filter('radio', {kind='high-pass', cutoff_hz=160}, {owner='room', room='start'}))
            assert(audio.set_filter('radio', {kind='reverb', room_size=0.6, damping=0.2, wet=0.5, width=0.8},
                {owner='current-room'}))
        )lua"}}),
         jsoncons::json::object(
             {{"id", "call"},
              {"kind", "call-scene"},
              {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}})});
    rooms.push_back(std::move(hall));
    auto event = [](jsoncons::json instruction) {
        return jsoncons::json(jsoncons::json::object(
            {{"id", instruction["id"]},
             {"timeline",
              jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
             {"completionDependencies", jsoncons::json::array()},
             {"instruction", std::move(instruction)}}));
    };
    auto instructions = noveltea::core::json_access::parse(R"json([
      {"id":"scene-filter","kind":"audio-filter","owner":"invocation","action":"upsert",
       "target":{"kind":"bus","purpose":"ambience"},"filterKind":"low-pass",
       "params":{"cutoffHz":400,"order":2,"wet":1},"fadeMs":0},
      {"id":"hold","kind":"wait-input","skippable":true},
      {"id":"call","kind":"call-dialogue","autosaveSafePoint":false,
       "dialogue":{"kind":"dialogue","id":"intro"},"startBlockId":null},
      {"id":"after-dialogue","kind":"wait-input","skippable":true},
      {"id":"clear-scene","kind":"audio-filter","owner":"invocation","action":"remove",
       "target":{"kind":"bus","purpose":"ambience"},"filterKind":"low-pass","params":null,"fadeMs":0},
      {"id":"after-scene","kind":"wait-input","skippable":true},
      {"id":"clear-current","kind":"audio-filter","owner":"active-room","action":"remove",
       "target":{"kind":"bus","purpose":"ambience"},"filterKind":"low-pass","params":null,"fadeMs":0},
      {"id":"after-current","kind":"wait-input","skippable":true}
    ])json")
                            .value();
    auto scene = noveltea::core::json_access::parse(R"json({
      "id":"opening","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
      "inputs":[],"outcomes":[],"stage":{"kind":"inherited"},
      "program":{"events":[]},"terminal":{"kind":"return","outcome":null}
    })json")
                     .value();
    for (const auto& instruction : (instructions).array_range())
        scene["program"]["events"].push_back(event(instruction));
    project["definitions"]["scenes"] = jsoncons::json::array({scene});
    project["definitions"]["dialogues"] = noveltea::core::json_access::parse(R"json([{
      "id":"intro","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
      "defaultSpeaker":null,"mediaSlots":[],"stageSlots":[],
      "settings":{"logMode":"everything","showDisabledChoices":true},
      "completion":{"kind":"return"},
      "program":{"entryBlockId":"start","edges":[],"blocks":[{
        "id":"start","kind":"sequence","defaultSpeaker":null,"segments":[
          {"id":"first","kind":"line","autosaveSafePoint":false,"effects":[],
           "cues":[{"id":"dialogue-filter","kind":"audio-filter","position":{"offset":0,"order":0},
                    "action":"upsert","target":{"kind":"bus","purpose":"ambience"},
                    "filterKind":"low-pass","params":{"cutoffHz":200,"order":2,"wet":1},"fadeMs":0}],
           "logged":true,"showOnce":false,"speaker":null,
           "text":{"markup":"plain","source":{"kind":"inline","text":"First"}}},
          {"id":"second","kind":"line","autosaveSafePoint":false,"effects":[],"cues":[],
           "logged":true,"showOnce":false,"speaker":null,
           "text":{"markup":"plain","source":{"kind":"inline","text":"Second"}}}
        ]}]}
    }])json")
                                              .value();
    const auto winner = [](jsoncons::json owner, int cutoff) {
        return jsoncons::json(jsoncons::json::object(
            {{"id", "winner"},
             {"type", "expect-audio-filter"},
             {"operator", "eq"},
             {"target", jsoncons::json::object({{"kind", "bus"}, {"purpose", "ambience"}})},
             {"filterKind", "low-pass"},
             {"absent", false},
             {"cutoffHz", cutoff},
             {"order", 2},
             {"wet", 1},
             {"declaringOwner", std::move(owner)}}));
    };
    const auto scene_filter =
        winner(jsoncons::json::object({{"kind", "scene"}, {"scene", "opening"}}), 400);
    const auto dialogue_filter =
        winner(jsoncons::json::object({{"kind", "dialogue"}, {"dialogue", "intro"}}), 200);
    const auto current_filter = winner(jsoncons::json::object({{"kind", "current-room"}}), 600);
    const auto named_filter =
        winner(jsoncons::json::object({{"kind", "named-room"}, {"room", "start"}}), 800);
    const auto session_filter = winner(jsoncons::json::object({{"kind", "session"}}), 1000);
    const auto room_audio = noveltea::core::json_access::parse(R"json([
      {"id":"session-loop","type":"expect-desired-audio","operator":"eq","instanceOwner":{"kind":"session"},
       "instanceId":"radio","absent":false,"asset":"radio","purpose":"ambience","loopRange":"full"},
      {"id":"named-loop","type":"expect-desired-audio","operator":"eq","instanceOwner":{"kind":"named-room","room":"start"},
       "instanceId":"radio","absent":false,"asset":"radio","purpose":"ambience","loopRange":"full"},
      {"id":"current-loop","type":"expect-desired-audio","operator":"eq","instanceOwner":{"kind":"current-room"},
       "instanceId":"radio","absent":false,"asset":"radio","purpose":"ambience","loopRange":"full"},
      {"id":"session-instance","type":"expect-audio-filter","operator":"eq",
       "target":{"kind":"instance","instanceOwner":{"kind":"session"},"instanceId":"radio"},
       "filterKind":"high-pass","absent":false,"cutoffHz":80,"order":4,"wet":1,"declaringOwner":{"kind":"session"}},
      {"id":"named-instance","type":"expect-audio-filter","operator":"eq",
       "target":{"kind":"instance","instanceOwner":{"kind":"named-room","room":"start"},"instanceId":"radio"},
       "filterKind":"high-pass","absent":false,"cutoffHz":160,"order":2,"wet":1,
       "declaringOwner":{"kind":"named-room","room":"start"}},
      {"id":"current-instance","type":"expect-audio-filter","operator":"eq",
       "target":{"kind":"instance","instanceOwner":{"kind":"current-room"},"instanceId":"radio"},
       "filterKind":"reverb","absent":false,"roomSize":0.6,"damping":0.2,"wet":0.5,"width":0.8,
       "declaringOwner":{"kind":"current-room"}}
    ])json")
                                .value();
    auto hall_audio = room_audio;
    for (const auto index : {1, 2}) {
        auto& loop = hall_audio[index];
        loop["absent"] = true;
        for (const auto* field : {"asset", "purpose", "loopRange"})
            loop.erase(field);
    }
    for (const auto index : {4, 5}) {
        auto& filter = hall_audio[index];
        filter["absent"] = true;
        filter["filterKind"] = "any";
        for (const auto* field :
             {"cutoffHz", "order", "wet", "roomSize", "damping", "width", "declaringOwner"})
            filter.erase(field);
    }
    jsoncons::json steps = jsoncons::json::array();
    auto step = [&](jsoncons::json input, const jsoncons::json& expected, bool in_hall = false) {
        auto observations = in_hall ? hall_audio : room_audio;
        observations.push_back(expected);
        steps.push_back(jsoncons::json::object({{"index", steps.size()},
                                                {"input", std::move(input)},
                                                {"expectations", std::move(observations)}}));
    };
    step(jsoncons::json::object({{"type", "advance-time"}, {"microseconds", 0}}), scene_filter);
    step(jsoncons::json::object({{"type", "continue"}}), scene_filter);
    step(jsoncons::json::object({{"type", "continue"}}), dialogue_filter);
    step(jsoncons::json::object({{"type", "continue"}}), scene_filter);
    step(jsoncons::json::object({{"type", "continue"}}), current_filter);
    step(jsoncons::json::object({{"type", "continue"}}), named_filter);
    step(jsoncons::json::object({{"type", "continue"}}), named_filter);
    step(jsoncons::json::object({{"type", "navigate"}, {"exit", "north"}}), session_filter, true);
    step(jsoncons::json::object({{"type", "rollback"}}), named_filter);
    step(jsoncons::json::object({{"type", "rollforward"}}), session_filter, true);
    const auto report = run_playback_steps(project, steps, jsoncons::json::array(), fixture.root());
    INFO(noveltea::core::json_access::dump(report));
    REQUIRE(report["steps"].size() == steps.size());
    for (const auto& entry : (report["steps"]).array_range()) {
        CHECK(entry["handled"] == true);
        for (const auto& expectation : (entry["expectations"]).array_range())
            CHECK(expectation["passed"] == true);
    }
    CHECK(report["passed"] == true);
}

TEST_CASE("headless player-loop uses isolated profile state and rejects mixed seeds atomically",
          "[player-loop]")
{
    auto project = load_minimal_compiled_project();
    project["unlocks"] =
        jsoncons::json::object({{"ending", jsoncons::json::object({{"kind", "ending"}})}});
    project["profileProperties"] =
        jsoncons::json::object({{"count", jsoncons::json::object({{"type", "integer"},
                                                                  {"nullable", false},
                                                                  {"hasDefault", true},
                                                                  {"defaultValue", 0}})}});
    const auto steps = noveltea::core::json_access::parse(R"json([
      {"index":0,"input":{"type":"set-profile-state","properties":{"count":2}},
       "expectations":[{"id":"seeded","type":"expect-profile-property","operator":"eq","propertyId":"count","value":2}]},
      {"index":1,"input":{"type":"advance-time","microseconds":0},"expectations":[]},
      {"index":2,"input":{"type":"set-profile-state","unlocks":["ending"],"properties":{"count":"invalid"}},
       "expectations":[{"id":"unchanged","type":"expect-profile-property","operator":"eq","propertyId":"count","value":2},
                       {"id":"not-unlocked","type":"expect-profile-unlocked","operator":"eq","unlockId":"ending","unlocked":false}]},
      {"index":3,"input":{"type":"set-profile-state","unlocks":["ending"],"properties":{"count":3}},
       "expectations":[{"id":"updated","type":"expect-profile-property","operator":"eq","propertyId":"count","value":3},
                       {"id":"unlocked","type":"expect-profile-unlocked","operator":"eq","unlockId":"ending"}]}
    ])json")
                           .value();
    const auto report = run_playback_steps(project, steps);
    REQUIRE(report["steps"].size() == 4);
    CHECK(report["passed"] == false);
    CHECK(report["steps"][0]["handled"] == true);
    CHECK(report["steps"][2]["handled"] == false);
    CHECK_FALSE(report["steps"][2]["diagnostics"].empty());
    CHECK(report["steps"][3]["handled"] == true);
    for (const auto& step : (report["steps"]).array_range())
        for (const auto& expectation : step["expectations"].array_range())
            CHECK(expectation["passed"] == true);

    const auto fresh = run_playback_steps(project, jsoncons::json::array(),
                                          noveltea::core::json_access::parse(R"json([
          {"id":"default","type":"expect-profile-property","operator":"eq","propertyId":"count","value":0},
          {"id":"locked","type":"expect-profile-unlocked","operator":"eq","unlockId":"ending","unlocked":false}
        ])json")
                                              .value());
    CHECK(fresh["passed"] == true);
}

TEST_CASE("headless player-loop clamps unavailable history and rejects an empty quicksave",
          "[player-loop]")
{
    auto project = load_minimal_compiled_project();
    project["settings"]["rollback"] = jsoncons::json::object({{"enabled", false}});
    const auto steps = noveltea::core::json_access::parse(R"json([
      {"index":0,"input":{"type":"rollback","clamp":true},"expectations":[
        {"id":"disabled","type":"expect-rollback-available","operator":"eq","canRollback":false,
         "canRollforward":false,"rollbackDepth":0,"rollforwardDepth":0}]},
      {"index":1,"input":{"type":"rollforward","clamp":true},"expectations":[]},
      {"index":2,"input":{"type":"rollback"},"expectations":[]},
      {"index":3,"input":{"type":"quick-load"},"expectations":[]},
      {"index":4,"input":{"type":"set-voice-locale","locale":null},"expectations":[]},
      {"index":5,"input":{"type":"set-voice-locale","locale":"undeclared"},"expectations":[]}
    ])json")
                           .value();
    const auto report = run_playback_steps(project, steps);
    REQUIRE(report["steps"].size() == 6);
    CHECK(report["passed"] == false);
    for (const auto index : {0, 1}) {
        CHECK(report["steps"][index]["handled"] == true);
        CHECK(report["steps"][index]["stepsApplied"] == 0);
    }
    CHECK(report["steps"][0]["expectations"][0]["passed"] == true);
    CHECK(report["steps"][2]["handled"] == false);
    CHECK(report["steps"][2]["stepsApplied"] == 0);
    REQUIRE_FALSE(report["steps"][3]["diagnostics"].empty());
    CHECK(report["steps"][3]["diagnostics"][0]["code"] == "checkpoint.quicksave_empty");
    CHECK(report["steps"][4]["handled"] == true);
    REQUIRE_FALSE(report["steps"][5]["diagnostics"].empty());
    CHECK(report["steps"][5]["diagnostics"][0]["code"] == "settings.unknown_voice_locale");
}

TEST_CASE("headless player-loop restores room history and quicksave independently of capture",
          "[player-loop]")
{
    auto project = load_minimal_compiled_project();
    auto& rooms = project["definitions"]["rooms"];
    auto hall = (rooms).at(0);
    hall["id"] = "hall";
    hall["exits"] = noveltea::core::json_access::parse(R"json([{
      "id":"south-exit","condition":{"kind":"always"},"direction":"south",
      "label":{"markup":"plain","source":{"kind":"inline","text":"South"}},
      "onRejected":[],"target":{"kind":"room","id":"start"},"transition":null
    }])json")
                        .value();
    (rooms).at(0)["exits"] = noveltea::core::json_access::parse(R"json([{
      "id":"north-exit","condition":{"kind":"always"},"direction":"north",
      "label":{"markup":"plain","source":{"kind":"inline","text":"North"}},
      "onRejected":[],"target":{"kind":"room","id":"hall"},"transition":null
    }])json")
                                 .value();
    rooms.push_back(std::move(hall));
    project["roomStageMounts"]["hall"] = jsoncons::json::array();
    SECTION("structured rollback and rollforward preserve the timeline")
    {
        const auto steps = noveltea::core::json_access::parse(R"json([
          {"index":0,"input":{"type":"navigate","exit":"north-exit"},"expectations":[
            {"id":"depth","type":"expect-rollback-available","operator":"eq","canRollback":true,
             "canRollforward":false,"rollbackDepth":1,"rollforwardDepth":0}]},
          {"index":1,"input":{"type":"rollback","steps":2},"expectations":[
            {"id":"untouched","type":"current-room","operator":"eq","roomId":"hall"}]},
          {"index":2,"input":{"type":"rollback","steps":9,"clamp":true},"expectations":[
            {"id":"restored","type":"current-room","operator":"eq","roomId":"start"},
            {"id":"future","type":"expect-rollback-available","operator":"eq","canRollback":false,
             "canRollforward":true,"rollbackDepth":0,"rollforwardDepth":1}]},
          {"index":3,"input":{"type":"rollforward"},"expectations":[
            {"id":"forward","type":"current-room","operator":"eq","roomId":"hall"}]},
          {"index":4,"input":{"type":"rollforward","clamp":true},"expectations":[]}
        ])json")
                               .value();
        const auto report = run_playback_steps(project, steps);
        INFO(noveltea::core::json_access::dump(report));
        CHECK(report["passed"] == false);
        REQUIRE(report["steps"].size() == 5);
        CHECK(report["steps"][1]["handled"] == false);
        CHECK(report["steps"][1]["stepsApplied"] == 0);
        CHECK(report["steps"][2]["stepsApplied"] == 1);
        CHECK(report["steps"][3]["stepsApplied"] == 1);
        CHECK(report["steps"][4]["stepsApplied"] == 0);
        for (const auto& step : (report["steps"]).array_range())
            for (const auto& expectation : step["expectations"].array_range())
                CHECK(expectation["passed"] == true);
    }
    SECTION("quicksave restores with Project rollback disabled")
    {
        project["settings"]["rollback"] = jsoncons::json::object({{"enabled", false}});
        const auto report = run_playback_steps(project, noveltea::core::json_access::parse(R"json([
          {"index":0,"input":{"type":"quick-save"},"expectations":[]},
          {"index":1,"input":{"type":"navigate","exit":"north-exit"},"expectations":[]},
          {"index":2,"input":{"type":"quick-load"},"expectations":[
            {"id":"restored","type":"current-room","operator":"eq","roomId":"start"},
            {"id":"disabled","type":"expect-rollback-available","operator":"eq","canRollback":false,
             "canRollforward":false,"rollbackDepth":0,"rollforwardDepth":0}]}
        ])json")
                                                            .value());
        INFO(noveltea::core::json_access::dump(report));
        CHECK(report["passed"] == true);
        CHECK(report["steps"][0]["handled"] == true);
        CHECK(report["steps"][2]["handled"] == true);
    }
    SECTION("ordinary tests never attempt rollback snapshot capture")
    {
        // A one-byte budget cannot hold any checkpoint: requesting capture
        // produces a warning, while ordinary runs must never produce it.
        project["settings"]["rollback"] =
            jsoncons::json::object({{"enabled", true}, {"memoryBudgetBytes", 1}});
        const auto steps = noveltea::core::json_access::parse(R"json([
          {"index":0,"input":{"type":"navigate","exit":"north-exit"},"expectations":[]}
        ])json")
                               .value();
        auto final = noveltea::core::json_access::parse(R"json([
          {"id":"no-capture","type":"diagnostic","operator":"absent","code":"rollback.checkpoint_budget_exceeded"}
        ])json")
                         .value();
        CHECK(run_playback_steps(project, steps, final)["passed"] == true);
        final[0]["operator"] = "present";
        final.push_back(jsoncons::json::object({{"id", "history"},
                                                {"type", "expect-rollback-available"},
                                                {"operator", "eq"},
                                                {"canRollback", false},
                                                {"canRollforward", false}}));
        const auto active = run_playback_steps(project, steps, final);
        INFO(noveltea::core::json_access::dump(active));
        CHECK(active["passed"] == true);
        project["settings"]["rollback"]["enabled"] = false;
        final[0]["operator"] = "absent";
        CHECK(run_playback_steps(project, steps, final)["passed"] == true);
    }
}

TEST_CASE("headless player-loop replays a seeded New Game Plus branch and scoped Scene choices",
          "[player-loop]")
{
    auto project = load_minimal_compiled_project();
    project["unlocks"] =
        jsoncons::json::object({{"ending", jsoncons::json::object({{"kind", "ending"}})}});
    project["profileProperties"] =
        jsoncons::json::object({{"count", jsoncons::json::object({{"type", "integer"},
                                                                  {"nullable", false},
                                                                  {"hasDefault", true},
                                                                  {"defaultValue", 0}})}});
    project["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}});
    project["definitions"]["scenes"] = noveltea::core::json_access::parse(R"json([{
      "id":"opening","displayName":{"markup":"plain","source":{"id":1,"kind":"message"}},
      "inputs":[],"outcomes":[],"stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
      "program":{"events":[
        {"id":"branch","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"branch","kind":"gameplay-effect-batch",
         "operations":[{"id":"check","kind":"if","condition":{"kind":"profile-unlocked","unlockId":"ending"},
           "then":[{"id":"yes","kind":"set-profile-property","propertyId":"count","value":7}],
           "else":[{"id":"no","kind":"set-profile-property","propertyId":"count","value":1}]}]}},
        {"id":"first","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"first","kind":"choice",
         "autosaveSafePoint":false,"prompt":null,"options":[
           {"id":"yes","label":{"markup":"plain","source":{"kind":"message","id":1}},
            "effects":[],"targetInstructionId":"second"}]}},
        {"id":"second","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"second","kind":"choice",
         "autosaveSafePoint":false,"prompt":null,"options":[
           {"id":"yes","label":{"markup":"plain","source":{"kind":"message","id":1}},
            "effects":[],"targetInstructionId":"after"}]}},
        {"id":"after","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"after","kind":"show-text",
         "autosaveSafePoint":false,"speaker":null,"seenKey":"shared-line",
         "text":{"markup":"plain","source":{"kind":"message","id":1}},"wait":"input"}},
        {"id":"stop","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"stop","kind":"wait-input","skippable":false}}
      ]},"terminal":{"kind":"complete-game"}
    }])json")
                                           .value();
    const auto steps = noveltea::core::json_access::parse(R"json([
      {"index":0,"input":{"type":"set-profile-state","unlocks":["ending"],"seen":[
        {"kind":"scene-choice","recordId":"opening","stepId":"first","optionId":"yes"}]},
       "expectations":[
        {"id":"first","type":"expect-seen","operator":"eq","target":{"kind":"scene-choice","recordId":"opening","stepId":"first","optionId":"yes"}},
        {"id":"second","type":"expect-seen","operator":"eq","target":{"kind":"scene-choice","recordId":"opening","stepId":"second","optionId":"yes"},"seen":false}]},
      {"index":1,"input":{"type":"advance-time","microseconds":0},"expectations":[
        {"id":"ng-plus","type":"expect-profile-property","operator":"eq","propertyId":"count","value":7}]},
      {"index":2,"input":{"type":"scene-choice","option":"yes"},"expectations":[
        {"id":"still-unseen","type":"expect-seen","operator":"eq","target":{"kind":"scene-choice","recordId":"opening","stepId":"second","optionId":"yes"},"seen":false}]},
      {"index":3,"input":{"type":"scene-choice","option":"yes"},"expectations":[
        {"id":"second-seen","type":"expect-seen","operator":"eq","target":{"kind":"scene-choice","recordId":"opening","stepId":"second","optionId":"yes"}}]},
      {"index":4,"input":{"type":"continue"},"expectations":[
        {"id":"line-seen","type":"expect-seen","operator":"eq","target":{"kind":"scene-text","recordId":"opening","seenKey":"shared-line"}}]}
    ])json")
                           .value();
    const auto recorded = run_playback_steps(project, steps);
    INFO(noveltea::core::json_access::dump(recorded));
    REQUIRE(recorded["passed"] == true);
    const auto replayed = run_playback_steps(project, steps);
    CHECK(replayed == recorded);
    const auto fresh = run_playback_steps(project, jsoncons::json::array(),
                                          noveltea::core::json_access::parse(R"json([
      {"id":"ordinary","type":"expect-profile-property","operator":"eq","propertyId":"count","value":1},
      {"id":"not-seeded","type":"expect-seen","operator":"eq","target":{"kind":"scene-choice","recordId":"opening","stepId":"first","optionId":"yes"},"seen":false}
    ])json")
                                              .value());
    INFO(noveltea::core::json_access::dump(fresh));
    CHECK(fresh["passed"] == true);
}

TEST_CASE("headless player-loop resolves Dialogue line aliases and choice identities atomically",
          "[player-loop]")
{
    auto project = load_minimal_compiled_project();
    project["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "opening"}})}});
    project["unlocks"] =
        jsoncons::json::object({{"ending", jsoncons::json::object({{"kind", "ending"}})}});
    project["definitions"]["dialogues"] = noveltea::core::json_access::parse(R"json([{
      "id":"opening","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
      "defaultSpeaker":null,"mediaSlots":[],"stageSlots":[],
      "settings":{"logMode":"everything","showDisabledChoices":true},
      "completion":{"kind":"room","room":{"kind":"room","id":"start"}},
      "includeChoicesInWindow":true,
      "program":{"entryBlockId":"start","edges":[
        {"id":"yes","kind":"choice","fromBlockId":"start","toBlockId":"next",
         "label":{"markup":"plain","source":{"kind":"inline","text":"Yes"}},
         "effects":[],"logged":true,"autosaveSafePoint":false}],
        "blocks":[{"id":"start","kind":"choice"},
          {"id":"next","kind":"sequence","defaultSpeaker":null,"segments":[
            {"id":"line","kind":"line","autosaveSafePoint":false,"effects":[],"cues":[],
             "logged":true,"showOnce":false,"speaker":null,"seenKey":"shared",
             "text":{"markup":"plain","source":{"kind":"inline","text":"Next"}}},
            {"id":"other","kind":"line","autosaveSafePoint":false,"effects":[],"cues":[],
             "logged":true,"showOnce":false,"speaker":null,
             "text":{"markup":"plain","source":{"kind":"inline","text":"Other"}}},
            {"id":"never","kind":"line","autosaveSafePoint":false,"effects":[],"cues":[],
             "logged":true,"showOnce":false,"speaker":null,"seenTracking":"never",
             "text":{"markup":"plain","source":{"kind":"inline","text":"Never"}}}
          ]}]}
    }])json")
                                              .value();
    const auto steps = noveltea::core::json_access::parse(R"json([
      {"index":0,"input":{"type":"set-profile-state","seen":[
        {"kind":"dialogue-line","recordId":"opening","seenKey":"shared"}]},
       "expectations":[
         {"id":"alias","type":"expect-seen","operator":"eq","target":{"kind":"dialogue-line","recordId":"opening","itemId":"line"}},
         {"id":"choice","type":"expect-seen","operator":"eq","target":{"kind":"dialogue-choice","recordId":"opening","itemId":"yes"},"seen":false}]},
      {"index":1,"input":{"type":"set-profile-state","unlocks":["ending"],"seen":[
        {"kind":"dialogue-line","recordId":"opening","itemId":"other"},
        {"kind":"dialogue-line","recordId":"opening","itemId":"never"}]},
       "expectations":[
         {"id":"locked","type":"expect-profile-unlocked","operator":"eq","unlockId":"ending","unlocked":false},
         {"id":"unseen","type":"expect-seen","operator":"eq","target":{"kind":"dialogue-line","recordId":"opening","itemId":"other"},"seen":false}]},
      {"index":2,"input":{"type":"advance-time","microseconds":0},"expectations":[]},
      {"index":3,"input":{"type":"set-profile-state","seen":[
        {"kind":"dialogue-choice","recordId":"opening","itemId":"yes"},
        {"kind":"dialogue-line","recordId":"opening","itemId":"other"}]},
       "expectations":[
         {"id":"choice","type":"expect-seen","operator":"eq","target":{"kind":"dialogue-choice","recordId":"opening","itemId":"yes"}},
         {"id":"other","type":"expect-seen","operator":"eq","target":{"kind":"dialogue-line","recordId":"opening","itemId":"other"}}]},
      {"index":4,"input":{"type":"dialogue-choice","edge":"yes"},"expectations":[
         {"id":"alias","type":"expect-seen","operator":"eq","target":{"kind":"dialogue-line","recordId":"opening","seenKey":"shared"}}]}
    ])json")
                           .value();
    const auto report = run_playback_steps(project, steps);
    INFO(noveltea::core::json_access::dump(report));
    CHECK(report["passed"] == false);
    REQUIRE(report["steps"].size() == 5);
    CHECK(report["steps"][0]["handled"] == true);
    CHECK(report["steps"][1]["handled"] == false);
    CHECK(report["steps"][1]["diagnostics"][0]["code"] == "profile.invalid_seen_target");
    CHECK(report["steps"][3]["handled"] == true);
    CHECK(report["steps"][4]["handled"] == true);
    for (const auto& step : (report["steps"]).array_range())
        for (const auto& expectation : step["expectations"].array_range())
            CHECK(expectation["passed"] == true);
}

TEST_CASE("headless player-loop accepts explicit seenKey on dialogue and scene choices",
          "[player-loop]")
{
    auto project = load_minimal_compiled_project();
    project["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "opening"}})}});
    project["definitions"]["dialogues"] = noveltea::core::json_access::parse(R"json([{
      "id":"opening","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
      "defaultSpeaker":null,"mediaSlots":[],"stageSlots":[],
      "settings":{"logMode":"everything","showDisabledChoices":true},
      "completion":{"kind":"scene","scene":{"kind":"scene","id":"after"}},
      "program":{"entryBlockId":"start","edges":[
        {"id":"yes","kind":"choice","fromBlockId":"start","toBlockId":"next",
         "label":{"markup":"plain","source":{"kind":"inline","text":"Yes"}},
         "effects":[],"logged":true,"autosaveSafePoint":false,"seenKey":"shared-choice"}],
        "blocks":[{"id":"start","kind":"choice"},
          {"id":"next","kind":"sequence","defaultSpeaker":null,"segments":[
            {"id":"line","kind":"line","autosaveSafePoint":false,"effects":[],"cues":[],
             "logged":true,"showOnce":false,"speaker":null,
             "text":{"markup":"plain","source":{"kind":"inline","text":"Next"}}}
          ]}]}
    }])json")
                                              .value();
    project["definitions"]["scenes"] = noveltea::core::json_access::parse(R"json([{
      "id":"after","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
      "inputs":[],"outcomes":[],"stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
      "program":{"events":[
        {"id":"pick","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{
          "id":"pick","kind":"choice","prompt":null,"autosaveSafePoint":false,
          "options":[
            {"id":"opt-a","label":{"markup":"plain","source":{"kind":"inline","text":"A"}},
             "effects":[],"seenKey":"scene-choice-key","targetInstructionId":"done"}
          ]}},
        {"id":"done","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{
          "id":"done","kind":"show-text","speaker":null,"autosaveSafePoint":false,"wait":"input",
          "text":{"markup":"plain","source":{"kind":"inline","text":"Done"}}}}
      ]},"terminal":{"kind":"complete-game"}
    }])json")
                                           .value();
    const auto steps = noveltea::core::json_access::parse(R"json([
      {"index":0,"input":{"type":"set-profile-state","seen":[
        {"kind":"dialogue-choice","recordId":"opening","seenKey":"shared-choice"},
        {"kind":"scene-choice","recordId":"after","seenKey":"scene-choice-key"}]},
       "expectations":[
         {"id":"d-key","type":"expect-seen","operator":"eq",
          "target":{"kind":"dialogue-choice","recordId":"opening","seenKey":"shared-choice"}},
         {"id":"d-item","type":"expect-seen","operator":"eq",
          "target":{"kind":"dialogue-choice","recordId":"opening","itemId":"yes"}},
         {"id":"s-key","type":"expect-seen","operator":"eq",
          "target":{"kind":"scene-choice","recordId":"after","seenKey":"scene-choice-key"}},
         {"id":"s-item","type":"expect-seen","operator":"eq",
          "target":{"kind":"scene-choice","recordId":"after","stepId":"pick","optionId":"opt-a"}}]}
    ])json")
                           .value();
    const auto report = run_playback_steps(project, steps);
    INFO(noveltea::core::json_access::dump(report));
    CHECK(report["passed"] == true);
}

TEST_CASE("headless set-voice-locale drives purpose-aware Voice asset resolution", "[player-loop]")
{
    ProjectRootFixture project_root;
    std::filesystem::create_directories(project_root.root() / "assets");
    {
        std::ofstream en_voice(project_root.root() / "assets" / "voice_en.ogg", std::ios::binary);
        REQUIRE(en_voice.good());
        en_voice << "OggS-en";
    }
    auto project = load_minimal_compiled_project();
    project["flowPrediction"] = nullptr;
    project["localization"]["audioLocales"] = jsoncons::json::array({"ja"});
    project["resources"]["assets"] = noveltea::core::json_access::parse(R"json([
      {"id":"voice-line","kind":"audio","path":"assets/voice_en.ogg","aliases":[],
       "localized":[{"locale":"ja","state":"variant","asset":{"kind":"asset","id":"voice-line-ja"}}]},
      {"id":"voice-line-ja","kind":"audio","path":"assets/voice_ja_missing.ogg","aliases":[]}
    ])json")
                                         .value();
    project["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "voice"}})}});
    project["definitions"]["scenes"] = noveltea::core::json_access::parse(R"json([{
      "id":"voice","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
      "inputs":[],"outcomes":[],"stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
      "program":{"events":[
        {"id":"say","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{
          "id":"say","kind":"audio-cue","action":"play","purpose":"voice",
          "lifetime":"one-shot","owner":"invocation","instanceId":null,"replacementGroup":null,
          "asset":{"kind":"asset","id":"voice-line"},"fadeMs":0,"gain":1.0,"pan":0.0,
          "spatialBinding":null,"pausePolicy":"gameplay","causality":"causal","synchronized":false,
          "skipBehavior":"suppress","waitForCompletion":false}},
        {"id":"hold","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{
          "id":"hold","kind":"show-text","speaker":null,"autosaveSafePoint":false,"wait":"input",
          "text":{"markup":"plain","source":{"kind":"inline","text":"Spoken"}}}}
      ]},"terminal":{"kind":"complete-game"}
    }])json")
                                           .value();

    const auto run_with_voice = [&](jsoncons::json voice_locale) {
        const jsoncons::json request = jsoncons::json::object({
            {"project", project},
            {"projectRoot", project_root.root().string()},
            {"spec", jsoncons::json::object(
                         {{"schema", "noveltea.editor.playback"},
                          {"version", 1},
                          {"id", "voice-locale"},
                          {"steps", jsoncons::json::array({
                                        jsoncons::json::object(
                                            {{"index", 0},
                                             {"input", jsoncons::json::object(
                                                           {{"type", "set-voice-locale"},
                                                            {"locale", std::move(voice_locale)}})},
                                             {"expectations", jsoncons::json::array()}}),
                                    })},
                          {"finalExpectations", jsoncons::json::array()}})},
        });
        const auto result =
            noveltea::tooling::run_headless_test(noveltea::core::json_access::dump(request));
        INFO(result.response_json);
        REQUIRE(result.exit_code == 0);
        const auto response = noveltea::core::json_access::parse(result.response_json).value();
        REQUIRE(noveltea::core::json_access::value_or(response, "ok", false));
        return response["report"];
    };

    const auto en_report = run_with_voice(nullptr);
    INFO(noveltea::core::json_access::dump(en_report));
    CHECK(en_report["passed"] == true);

    const auto ja_report = run_with_voice("ja");
    INFO(noveltea::core::json_access::dump(ja_report));
    CHECK(ja_report["passed"] == false);
}

TEST_CASE("native semantic playback evaluates typed expectations after a settled step")
{
    const auto report = run_playback(jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "room"}, {"type", "current-room"}, {"operator", "eq"}, {"roomId", "start"}}),
         jsoncons::json::object({{"id", "no-error"},
                                 {"type", "diagnostic"},
                                 {"operator", "absent"},
                                 {"code", "runtime.synthetic"}})}));

    CHECK(report["passed"] == true);
    REQUIRE(report["steps"].size() == 1);
    REQUIRE(report["steps"][0]["expectations"].size() == 2);
    CHECK(report["steps"][0]["expectations"][0]["id"] == "room");
    CHECK(report["steps"][0]["expectations"][0]["passed"] == true);
    CHECK(report["steps"][0]["expectations"][1]["passed"] == true);
}

TEST_CASE("native semantic playback reports failed step and final expectations deterministically")
{
    const auto report =
        run_playback(jsoncons::json::array({jsoncons::json::object({{"id", "wrong-room"},
                                                                    {"type", "current-room"},
                                                                    {"operator", "eq"},
                                                                    {"roomId", "elsewhere"}})}),
                     jsoncons::json::array({jsoncons::json::object({{"id", "final-room"},
                                                                    {"type", "current-room"},
                                                                    {"operator", "eq"},
                                                                    {"roomId", "elsewhere"}})}));

    CHECK(report["passed"] == false);
    CHECK(report["steps"][0]["expectations"][0]["passed"] == false);
    CHECK(report["steps"][0]["expectations"][0]["message"] == "Current Room did not match.");
    REQUIRE(report["finalExpectations"].size() == 1);
    CHECK(report["finalExpectations"][0]["passed"] == false);
}

TEST_CASE("native spatial playback checks settled geometry and pre-action warning policy",
          "[spatial][clickability]")
{
    ProjectRootFixture root;
    auto project = load_minimal_compiled_project();
    auto& room = project["definitions"]["rooms"][0];
    room["features"].push_back(noveltea::core::json_access::parse(R"({
        "id":"door","label":"Door","inventories":[],"properties":[],
        "propertyAssignments":[],"traits":[]
    })")
                                   .value());
    project["stages"][0]["nodes"].push_back(noveltea::core::json_access::parse(R"({
        "id":"door",
        "inputRegions":[{"id":"door","shape":"rect",
            "rect":{"x":1922,"y":500,"width":20,"height":50},"hitTolerance":5}]
    })")
                                                .value());
    project["roomStageMounts"]["start"][0]["regionBindings"] =
        noveltea::core::json_access::parse(R"([
        {"node":{"compositionInstances":[],"terminal":["door"]},
         "regionId":"door","target":{"kind":"owner-feature","featureId":"door"}}
    ])")
            .value();
    const auto expectation = noveltea::core::json_access::parse(R"({
        "id":"door-clickable","type":"spatial-clickable","operator":"present",
        "targetKind":"room-feature","targetId":"door","roomId":"start"
    })")
                                 .value();
    auto spec = noveltea::core::json_access::parse(R"({
        "schema":"noveltea.editor.playback","version":1,"id":"spatial",
        "steps":[{"index":0,"input":{"type":"advance-time","microseconds":0},
                  "expectations":[]},
                 {"index":1,"input":{"type":"open-verb-menu",
                    "subject":{"kind":"feature","ownerKind":"room","ownerId":"start","featureId":"door"}},
                  "verifyClickable":true,"expectations":[]}],
        "finalExpectations":[]
    })")
                    .value();
    spec["steps"][0]["expectations"].push_back(expectation);
    const auto run = [&](bool sweep = false) {
        const jsoncons::json request =
            jsoncons::json::object({{"project", project},
                                    {"projectRoot", root.root().string()},
                                    {"spec", spec},
                                    {"verifySpatial", sweep}});
        const auto result =
            noveltea::tooling::run_headless_test(noveltea::core::json_access::dump(request));
        INFO(result.response_json);
        REQUIRE(result.exit_code == 0);
        const auto response = noveltea::core::json_access::parse(result.response_json).value();
        REQUIRE(response["ok"] == true);
        return response["report"];
    };
    auto report = run();
    CHECK(report["steps"][0]["expectations"][0]["spatial"]["verdict"] == "verified");
    CHECK(report["steps"][1]["preActionSpatial"]["verdict"] == "verified");
    CHECK(report["steps"][1]["handled"] == true);
    CHECK(report["passed"] == true);

    auto& target = project["stages"][0]["nodes"][1];
    target["inputRegions"][0]["rect"]["x"] = 1926;
    spec["steps"][1].erase("verifyClickable");
    report = run(true);
    CHECK(report["steps"][0]["expectations"][0]["spatial"]["verdict"] == "proven-unreachable");
    CHECK(report["steps"][1]["preActionSpatial"]["verdict"] == "proven-unreachable");
    CHECK(report["steps"][1]["handled"] == false);
    CHECK(report["passed"] == false);

    // A neutral region hidden beneath a Controller may be enabled or
    // re-created live. The semantic activation must still execute.
    target["controller"] = jsoncons::json::object(
        {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "bootstrap"}})}});
    target["visible"] = false;
    report = run(true);
    CHECK(report["steps"][0]["expectations"][0]["spatial"]["verdict"] == "inconclusive");
    CHECK(report["steps"][0]["expectations"][0]["passed"] == false);
    CHECK(report["steps"][1]["preActionSpatial"]["warning"]["code"] == "test.spatial.inconclusive");
    CHECK(report["steps"][1]["handled"] == true);
    CHECK(report["steps"][1]["diagnostics"].empty());
    CHECK(report["passed"] == false);
    spec["steps"][0]["expectations"][0]["allowInconclusive"] = true;
    spec["finalExpectations"].push_back(spec["steps"][0]["expectations"][0]);
    report = run(true);
    CHECK(report["steps"][0]["expectations"][0]["passed"] == true);
    CHECK(report["finalExpectations"][0]["spatial"]["warning"]["code"] ==
          "test.spatial.inconclusive");
    CHECK(report["finalExpectations"][0]["passed"] == true);
    CHECK(report["passed"] == true);
}

TEST_CASE(
    "native test suite orders entries, continues after failures and errors, and preserves reports")
{
    const auto passing_spec =
        jsoncons::json(jsoncons::json::object({{"schema", "noveltea.editor.playback"},
                                               {"version", 1},
                                               {"id", "z-pass"},
                                               {"steps", jsoncons::json::array()},
                                               {"finalExpectations", jsoncons::json::array()}}));
    auto failing_spec = passing_spec;
    failing_spec["id"] = "a-fail";
    failing_spec["finalExpectations"] =
        jsoncons::json::array({jsoncons::json::object({{"id", "wrong-room"},
                                                       {"type", "current-room"},
                                                       {"operator", "eq"},
                                                       {"roomId", "elsewhere"}})});
    ProjectRootFixture project_root;
    const jsoncons::json request = jsoncons::json::object(
        {{"project", load_minimal_compiled_project()},
         {"projectRoot", project_root.root().string()},
         {"catalog",
          jsoncons::json::object(
              {{"schema", "noveltea.runtime-test-catalog"},
               {"entries", jsoncons::json::array(
                               {jsoncons::json::object({{"id", "z-pass"},
                                                        {"status", "runnable"},
                                                        {"runner", "runtime"},
                                                        {"spec", passing_spec}}),
                                jsoncons::json::object({{"id", "m-error"},
                                                        {"status", "runnable"},
                                                        {"runner", "runtime"},
                                                        {"spec", jsoncons::json::object()}}),
                                jsoncons::json::object(
                                    {{"id", "b-blocked"},
                                     {"status", "blocked"},
                                     {"diagnostics", jsoncons::json::array({jsoncons::json::object(
                                                         {{"severity", "error"},
                                                          {"path", "/tests/b-blocked"},
                                                          {"message", "Not ready."}})})}}),
                                jsoncons::json::object({{"id", "a-fail"},
                                                        {"status", "runnable"},
                                                        {"runner", "runtime"},
                                                        {"spec", failing_spec}})})}})}});

    const auto result =
        noveltea::tooling::run_test_suite(noveltea::core::json_access::dump(request));
    REQUIRE(result.exit_code == 0);
    const auto response = noveltea::core::json_access::parse(result.response_json).value();
    REQUIRE(response["ok"] == true);
    CHECK(response["success"] == false);
    const auto& report = response["report"];
    CHECK(report["counts"] ==
          jsoncons::json(jsoncons::json::object(
              {{"total", 4}, {"passed", 1}, {"failed", 1}, {"blocked", 1}, {"error", 1}})));
    REQUIRE(report["entries"].size() == 4);
    CHECK(report["entries"][0]["id"] == "a-fail");
    CHECK(report["entries"][0]["status"] == "failed");
    CHECK(report["entries"][0]["report"]["passed"] == false);
    CHECK(report["entries"][1]["id"] == "b-blocked");
    CHECK(report["entries"][1]["status"] == "blocked");
    CHECK(report["entries"][1]["diagnostics"][0]["message"] == "Not ready.");
    CHECK(report["entries"][2]["id"] == "m-error");
    CHECK(report["entries"][2]["status"] == "error");
    CHECK_FALSE(report["entries"][2]["diagnostics"].empty());
    CHECK(report["entries"][3]["id"] == "z-pass");
    CHECK(report["entries"][3]["status"] == "passed");
    CHECK(report["entries"][3]["report"]["passed"] == true);
}

TEST_CASE("native test suite admits system-owned preset shader binaries without package entries")
{
    ProjectRootFixture project_root;
    const jsoncons::json shader_materials = jsoncons::json::object({
        {"schema", "noveltea.shader-materials"},
        {"shaders",
         jsoncons::json::object(
             {{"preset-engine2d",
               jsoncons::json::object(
                   {{"display_name", "Preset Engine2D"},
                    {"interface_contract", "noveltea.material-preset:engine-2d:1"},
                    {"interface_fingerprint",
                     "sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013"},
                    {"roles", jsoncons::json::array({"engine-2d"})},
                    {"role_bindings", jsoncons::json::object()},
                    {"stages",
                     jsoncons::json::object(
                         {{"vertex",
                           jsoncons::json::object(
                               {{"compiled",
                                 jsoncons::json::object(
                                     {{"glsl-330",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "system:/shaders/bgfx/glsl-330/quad.vs.bin"}})},
                                      {"metal",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "system:/shaders/bgfx/metal/quad.vs.bin"}})}})}})},
                          {"fragment",
                           jsoncons::json::object(
                               {{"compiled",
                                 jsoncons::json::object(
                                     {{"glsl-330",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "system:/shaders/bgfx/glsl-330/quad.fs.bin"}})},
                                      {"metal",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "system:/shaders/bgfx/metal/quad.fs.bin"}})}})}})}})},
                    {"uniforms", jsoncons::json::object()},
                    {"samplers", jsoncons::json::object()}})}})},
        {"materials", jsoncons::json::object(
                          {{"preset-material",
                            jsoncons::json::object({{"display_name", "Preset Material"},
                                                    {"role", "engine-2d"},
                                                    {"shader", "preset-engine2d"},
                                                    {"uniforms", jsoncons::json::object()},
                                                    {"textures", jsoncons::json::object()}})}})},
    });
    const jsoncons::json spec =
        jsoncons::json::object({{"schema", "noveltea.editor.playback"},
                                {"version", 1},
                                {"id", "system-preset"},
                                {"steps", jsoncons::json::array()},
                                {"finalExpectations", jsoncons::json::array()}});
    const jsoncons::json request = jsoncons::json::object(
        {{"project", load_minimal_compiled_project()},
         {"projectRoot", project_root.root().string()},
         {"shaderMaterialMetadata", shader_materials},
         {"shaderVariants", jsoncons::json::array({"glsl-330"})},
         {"catalog",
          jsoncons::json::object(
              {{"schema", "noveltea.runtime-test-catalog"},
               {"entries", jsoncons::json::array({jsoncons::json::object({{"id", "system-preset"},
                                                                          {"status", "runnable"},
                                                                          {"runner", "runtime"},
                                                                          {"spec", spec}})})}})}});

    const auto result =
        noveltea::tooling::run_test_suite(noveltea::core::json_access::dump(request));
    INFO(result.response_json);
    REQUIRE(result.exit_code == 0);
    const auto response = noveltea::core::json_access::parse(result.response_json).value();
    REQUIRE(response["ok"] == true);
    CHECK(response["success"] == true);
    CHECK(response["report"]["counts"]["passed"] == 1);
}

TEST_CASE("native test suite preserves external UI runner failures")
{
    ProjectRootFixture project_root;
#if defined(_WIN32)
    const char* command = std::getenv("COMSPEC");
    REQUIRE(command != nullptr);
    ScopedEnvironmentVariable runner("NOVELTEA_ENGINE_WORKER", command);
#else
    ScopedEnvironmentVariable runner("NOVELTEA_ENGINE_WORKER", "/usr/bin/false");
#endif
    const jsoncons::json request = jsoncons::json::object(
        {{"project", load_minimal_compiled_project()},
         {"projectRoot", project_root.root().string()},
         {"catalog",
          jsoncons::json::object(
              {{"schema", "noveltea.runtime-test-catalog"},
               {"entries",
                jsoncons::json::array({jsoncons::json::object(
                    {{"id", "ui-error"},
                     {"status", "runnable"},
                     {"runner", "runtime-ui"},
                     {"spec", jsoncons::json::object(
                                  {{"schema", "noveltea.editor.playback"},
                                   {"version", 1},
                                   {"id", "ui-error"},
                                   {"steps", jsoncons::json::array()},
                                   {"finalExpectations", jsoncons::json::array()}})}})})}})}});

    const auto result =
        noveltea::tooling::run_test_suite(noveltea::core::json_access::dump(request));
    REQUIRE(result.exit_code == 0);
    const auto response = noveltea::core::json_access::parse(result.response_json).value();
    REQUIRE(response["ok"] == true);
    REQUIRE(response["report"]["entries"].size() == 1);
    const auto& entry = response["report"]["entries"][0];
    CHECK(entry["status"] == "error");
    REQUIRE(entry["diagnostics"].size() == 1);
    CHECK(entry["diagnostics"][0]["message"].as<std::string>().find(
              "Runtime UI Test runner did not produce a response") != std::string::npos);
    CHECK(entry["diagnostics"][0]["message"].as<std::string>().find("status") != std::string::npos);
    CHECK(entry["diagnostics"][0]["message"].as<std::string>().find("Evidence retained at") !=
          std::string::npos);
    CHECK(entry["diagnostics"][0]["message"].as<std::string>().find("runner.log") !=
          std::string::npos);
}

TEST_CASE("native test suite treats blocked-only and empty catalogs as successful")
{
    ProjectRootFixture project_root;
    for (const auto& entries : std::vector<jsoncons::json>{
             jsoncons::json::array(),
             jsoncons::json::array({jsoncons::json::object(
                 {{"id", "blocked"},
                  {"status", "blocked"},
                  {"diagnostics", jsoncons::json::array({jsoncons::json::object(
                                      {{"severity", "error"},
                                       {"path", "/tests/blocked"},
                                       {"message", "Not ready."}})})}})})}) {
        const jsoncons::json request = jsoncons::json::object(
            {{"project", load_minimal_compiled_project()},
             {"projectRoot", project_root.root().string()},
             {"catalog", jsoncons::json::object({{"schema", "noveltea.runtime-test-catalog"},
                                                 {"entries", entries}})}});
        const auto result =
            noveltea::tooling::run_test_suite(noveltea::core::json_access::dump(request));
        REQUIRE(result.exit_code == 0);
        const auto response = noveltea::core::json_access::parse(result.response_json).value();
        CHECK(response["ok"] == true);
        CHECK(response["success"] == true);
        CHECK(response["report"]["counts"]["failed"] == 0);
        CHECK(response["report"]["counts"]["error"] == 0);
    }
}

TEST_CASE("native test suite reports invalid compiled project as a suite-level failure")
{
    const jsoncons::json request = jsoncons::json::object(
        {{"project", jsoncons::json::object()},
         {"catalog", jsoncons::json::object({{"schema", "noveltea.runtime-test-catalog"},
                                             {"entries", jsoncons::json::array()}})}});
    const auto result =
        noveltea::tooling::run_test_suite(noveltea::core::json_access::dump(request));
    CHECK(result.exit_code == 1);
    const auto response = noveltea::core::json_access::parse(result.response_json).value();
    CHECK(response["ok"] == false);
    CHECK_FALSE(response.contains("report"));
}

TEST_CASE("native package export admits semantic shaders sharing compiled binaries")
{
    const auto shared_hash =
        "sha256:" + noveltea::core::sha256_hex(std::as_bytes(std::span("x", std::size_t{1})));
    ProjectRootFixture project_root;
    const auto shader_root = project_root.root() / ".noveltea" / "build";
    const auto vertex_path = shader_root / "shaders" / "derived" / "glsl-330" / "shared.vs.bin";
    const auto fragment_path = shader_root / "shaders" / "derived" / "glsl-330" / "shared.fs.bin";
    std::filesystem::create_directories(vertex_path.parent_path());
    for (const auto& path : {vertex_path, fragment_path}) {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE(output.good());
        output << 'x';
        REQUIRE(output.good());
    }

    const auto shader = [&](std::string_view label) {
        return jsoncons::json(jsoncons::json::object({
            {"display_name", label},
            {"interface_contract", "noveltea.material-preset:engine-2d:1"},
            {"interface_fingerprint",
             "sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013"},
            {"roles", jsoncons::json::array({"engine-2d"})},
            {"role_bindings", jsoncons::json::object()},
            {"stages",
             jsoncons::json::object(
                 {{"vertex",
                   jsoncons::json::object(
                       {{"compiled",
                         jsoncons::json::object(
                             {{"glsl-330", jsoncons::json::object(
                                               {{"runtimePath",
                                                 "project:/shaders/derived/glsl-330/shared.vs.bin"},
                                                {"byteHash", shared_hash},
                                                {"byteSize", 1U}})}})}})},
                  {"fragment",
                   jsoncons::json::object(
                       {{"compiled",
                         jsoncons::json::object(
                             {{"glsl-330", jsoncons::json::object(
                                               {{"runtimePath",
                                                 "project:/shaders/derived/glsl-330/shared.fs.bin"},
                                                {"byteHash", shared_hash},
                                                {"byteSize", 1U}})}})}})}})},
            {"uniforms", jsoncons::json::object()},
            {"samplers", jsoncons::json::object()},
        }));
    };
    const jsoncons::json shader_materials = jsoncons::json::object({
        {"schema", "noveltea.shader-materials"},
        {"shaders",
         jsoncons::json::object({{"material-a", shader("A")}, {"material-b", shader("B")}})},
        {"materials",
         jsoncons::json::object(
             {{"a", jsoncons::json::object({{"display_name", "A"},
                                            {"role", "engine-2d"},
                                            {"shader", "material-a"},
                                            {"uniforms", jsoncons::json::object()},
                                            {"textures", jsoncons::json::object()}})},
              {"b", jsoncons::json::object({{"display_name", "B"},
                                            {"role", "engine-2d"},
                                            {"shader", "material-b"},
                                            {"uniforms", jsoncons::json::object()},
                                            {"textures", jsoncons::json::object()}})}})},
    });
    const jsoncons::json options = jsoncons::json::object({
        {"projectName", "Shared Shader Export"},
        {"projectVersion", "1.0"},
        {"display",
         jsoncons::json::object(
             {{"reference_resolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
              {"world_raster_policy", "capped"},
              {"bar_color", "#000000"}})},
        {"accessibility",
         jsoncons::json::object(
             {{"ui_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})},
              {"text_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})}})},
        {"shaderAssetRoot", shader_root.string()},
        {"shaderVariants", jsoncons::json::array({"glsl-330"})},
        {"shaderMaterialMetadata", shader_materials},
        {"requiredShaderBinaryPaths",
         jsoncons::json::array(
             {"shaders/derived/glsl-330/shared.vs.bin", "shaders/derived/glsl-330/shared.fs.bin"})},
        {"fileEntries", jsoncons::json::array({jsoncons::json::object(
                            {{"source", (project_root.root() / "scripts/bootstrap.lua").string()},
                             {"packagePath", "scripts/bootstrap.lua"},
                             {"storage", "auto"}})})},
    });
    const jsoncons::json request = jsoncons::json::object({
        {"project", load_minimal_compiled_project()},
        {"outputPath", (project_root.root() / "shared-shaders.ntpkg").string()},
        {"options", options},
    });

    const auto result =
        noveltea::tooling::export_package(noveltea::core::json_access::dump(request));
    INFO(result.response_json);
    REQUIRE(result.exit_code == 0);
    const auto response = noveltea::core::json_access::parse(result.response_json).value();

    CHECK(noveltea::core::json_access::value_or(response, "ok", false));
    CHECK(noveltea::core::json_access::value_or(response, "success", false));
}

TEST_CASE("package export certifies prepared video through the normal media inventory")
{
    ProjectRootFixture root;
    auto project = load_minimal_compiled_project();
    project["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "video"},
                                {"kind", "video"},
                                {"path", "assets/video/source.mov"},
                                {"aliases", jsoncons::json::array()}}));
    project["resources"]["animations"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "video-animation"},
         {"canvas", jsoncons::json::object({{"width", 96}, {"height", 64}})},
         {"defaultMotionId", "idle"},
         {"motions", jsoncons::json::array({jsoncons::json::object(
                         {{"id", "idle"},
                          {"kind", "video"},
                          {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "video"}})},
                          {"markers", jsoncons::json::array()}})})}})});
    const std::string browser = "assets/.prepared-media/" + std::string(64, 'a') + "/opaque.webm";
    const jsoncons::json media = jsoncons::json::object(
        {{"schema", "noveltea.private.prepared-media"},
         {"version", 1},
         {"videos",
          jsoncons::json::array({jsoncons::json::object(
              {{"assetId", "video"},
               {"representation", "opaque-vp9-webm"},
               {"contentHash", std::string(64, 'a')},
               {"samples", jsoncons::json::array({jsoncons::json::object({{"durationMs", 1000}})})},
               {"browserVideo",
                jsoncons::json::object({{"path", browser}, {"width", 96}, {"height", 64}})}})})}});
    jsoncons::json files = jsoncons::json::array();
    for (const auto& path : {std::string{"scripts/bootstrap.lua"}, browser})
        files.push_back(
            jsoncons::json::object({{"source", (root.root() / "scripts/bootstrap.lua").string()},
                                    {"packagePath", path},
                                    {"storage", "auto"}}));
    jsoncons::json request = jsoncons::json::object(
        {{"project", project},
         {"outputPath", (root.root() / "video.ntpkg").string()},
         {"options",
          jsoncons::json::object(
              {{"projectName", "Video Export"},
               {"projectVersion", "1.0"},
               {"display", jsoncons::json::object(
                               {{"reference_resolution",
                                 jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
                                {"world_raster_policy", "capped"},
                                {"bar_color", "#000000"}})},
               {"accessibility",
                jsoncons::json::object(
                    {{"ui_scale", jsoncons::json::object(
                                      {{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})},
                     {"text_scale",
                      jsoncons::json::object(
                          {{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})}})},
               {"fileEntries", files},
               {"textEntries", jsoncons::json::array({jsoncons::json::object(
                                   {{"packagePath", "assets/.prepared-media/manifest.json"},
                                    {"text", noveltea::core::json_access::dump(media)},
                                    {"storage", "compressed"}})})}})}});
    auto result = noveltea::tooling::export_package(noveltea::core::json_access::dump(request));
    INFO(result.response_json);
    CHECK(result.exit_code == 0);
    auto leaked = request;
    auto original = files.at(0);
    original["packagePath"] = "assets/video/source.mov";
    leaked["options"]["fileEntries"].push_back(original);
    result = noveltea::tooling::export_package(noveltea::core::json_access::dump(leaked));
    CHECK(result.exit_code != 0);
    CHECK(result.response_json.find("runtime_package.unexpected_video_source") !=
          std::string::npos);
    request["options"]["fileEntries"].erase(
        request["options"]["fileEntries"].array_range().begin() + 1);
    result = noveltea::tooling::export_package(noveltea::core::json_access::dump(request));
    CHECK(result.exit_code != 0);
    CHECK(result.response_json.find("export.missing_prepared_media") != std::string::npos);
}

TEST_CASE("native UI playback marks compiled-project admission failures for cache recovery")
{
    ScopedEnvironmentVariable worker("NOVELTEA_ENGINE_WORKER", engine_worker_for_test());
    const jsoncons::json request = jsoncons::json::object({
        {"project",
         jsoncons::json(jsoncons::json::object({{"schema", "noveltea.compiled.project"}}))},
        {"spec", jsoncons::json::object({{"schema", "noveltea.editor.playback"},
                                         {"version", 1},
                                         {"id", "invalid-ui-project"},
                                         {"steps", jsoncons::json::array()},
                                         {"finalExpectations", jsoncons::json::array()}})},
    });

    const auto result = noveltea::tooling::run_ui_test(noveltea::core::json_access::dump(request));
    const auto response = noveltea::core::json_access::parse(result.response_json).value();

    CHECK(noveltea::core::json_access::value_or(response, "ok", true) == false);
    CHECK(noveltea::core::json_access::value_or(response, "compiledProjectAdmissionRejected",
                                                false) == true);
}

TEST_CASE(
    "native UI playback drives file-backed RmlUi selector input into authoritative gameplay state")
{
    ScopedEnvironmentVariable worker("NOVELTEA_ENGINE_WORKER", engine_worker_for_test());
    const auto path =
        std::filesystem::path(NOVELTEA_SOURCE_DIR) /
        "editor/src/renderer/test/fixtures/compiled-project-golden/canonical-layout-signal.json";
    std::ifstream stream(path);
    REQUIRE(stream.good());
    auto project = noveltea::core::json_access::parse(stream).value();
    for (auto& system_layout : project["settings"]["systemLayouts"].array_range()) {
        if (noveltea::core::json_access::value_or(system_layout, "role", std::string{}) ==
            "game-hud")
            system_layout["layout"] = nullptr;
    }

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto project_root =
        std::filesystem::temp_directory_path() / ("noveltea-ui-playback-" + std::to_string(nonce));
    std::error_code cleanup_error;
    std::filesystem::remove_all(project_root, cleanup_error);
    struct TempProjectCleanup {
        std::filesystem::path root;
        ~TempProjectCleanup()
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }
    } cleanup{project_root};
    auto write_source = [&](const std::filesystem::path& relative, std::string_view text) {
        const auto target = project_root / relative;
        std::filesystem::create_directories(target.parent_path());
        std::ofstream output(target, std::ios::binary | std::ios::trunc);
        REQUIRE(output.good());
        output << text;
    };
    write_source("assets/ui/layout.rml", R"RML(<rml>
<head><style>body { width: 640px; height: 360px; } button { width: 180px; height: 48px; }</style></head>
<body><button id="confirm" onclick="layout_test.confirm(event, element, document)">Confirm</button></body>
</rml>)RML");
    write_source("assets/ui/layout.rcss", "");
    std::filesystem::create_directories(project_root / "assets/fonts");
    std::filesystem::copy_file(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                                   "engine/assets/system/fonts/LiberationSans.ttf",
                               project_root / "assets/fonts/main.ttf",
                               std::filesystem::copy_options::overwrite_existing);
    constexpr std::string_view layout_lua = R"LUA(
layout_test = layout_test or {}
function layout_test.confirm(event, element, document)
  local context = Game.mount_context()
  assert(context ~= nil)
  local ok, err = context:signal('confirm', { accepted = true })
  assert(ok, err)
end
return {}
)LUA";
    write_source("scripts/layout.lua", layout_lua);

    auto& layouts = project["resources"]["layouts"];
    auto layout = std::find_if(
        layouts.array_range().begin(), layouts.array_range().end(), [](const auto& candidate) {
            return noveltea::core::json_access::value_or(candidate, "id", std::string{}) ==
                   "stateful-overlay";
        });
    REQUIRE(layout != layouts.array_range().end());
    (*layout)["rml"] = jsoncons::json::object(
        {{"kind", "asset"},
         {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "text-rml"}})}});
    (*layout)["rcss"] = jsoncons::json::object(
        {{"kind", "asset"},
         {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "text-rcss"}})}});
    (*layout)["lua"] = jsoncons::json::object({{"kind", "inline"}, {"text", layout_lua}});
    (*layout)["script"] = jsoncons::json::object({{"enabled", true}, {"namespace", "layout_test"}});
    (*layout)["dependencies"] = jsoncons::json::object({
        {"fonts", jsoncons::json::array()},
        {"images", jsoncons::json::array()},
        {"materials", jsoncons::json::array()},
        {"scripts", jsoncons::json::array({"project:/scripts/layout.lua"})},
        {"stylesheets",
         jsoncons::json::array({jsoncons::json::object({{"kind", "asset"}, {"id", "text-rcss"}})})},
        {"data", jsoncons::json::array()},
    });

    // Keep the fixture's unrelated title Layout inert so this test isolates the file-backed
    // gameplay Layout while leaving the project-file Script Module available for runtime
    // certification through the same project-root mount.
    for (auto& candidate : layouts.array_range()) {
        if (noveltea::core::json_access::value_or(candidate, "id", std::string{}) != "hud-assets")
            continue;
        candidate["dependencies"] =
            jsoncons::json::object({{"fonts", jsoncons::json::array()},
                                    {"images", jsoncons::json::array()},
                                    {"materials", jsoncons::json::array()},
                                    {"scripts", jsoncons::json::array()},
                                    {"stylesheets", jsoncons::json::array()},
                                    {"data", jsoncons::json::array()}});
        candidate["rml"] = jsoncons::json::object({{"kind", "inline"}, {"text", "<div></div>"}});
        candidate["rcss"] = jsoncons::json::object({{"kind", "inline"}, {"text", ""}});
        candidate["lua"] = jsoncons::json::object({{"kind", "inline"}, {"text", ""}});
        candidate["script"]["enabled"] = false;
    }

    const auto shader_materials = noveltea::core::json_access::parse(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "sprite-shader":{"display_name":"Sprite",
          "interface_contract":"noveltea.material-preset:engine-2d:1",
          "interface_fingerprint":"sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013",
          "roles":["engine-2d"],"role_bindings":{},
          "stages":{"vertex":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.vs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}},
                    "fragment":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.fs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}}},
          "uniforms":{},"samplers":{"s_texColor":{"type":"texture2d","stage":0,"binding":null}}},
        "layout-shader":{"display_name":"Layout",
          "interface_contract":"noveltea.material-preset:rmlui-decorator:1",
          "interface_fingerprint":"sha256:37a8c2c7376e6990f8eea88cb53906c7bad9fd470f8c062ffafbcda96362a98e",
          "roles":["rmlui-decorator"],"role_bindings":{},
          "stages":{"vertex":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.vs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}},
                    "fragment":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.fs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}}},
          "uniforms":{},"samplers":{"s_texColor":{"type":"texture2d","stage":0,"binding":null}}}
      },
      "materials":{
        "sprite-material":{"display_name":"Sprite","role":"engine-2d",
          "shader":"sprite-shader","uniforms":{},"textures":{}},
        "layout-material":{"display_name":"Layout","role":"rmlui-decorator",
          "shader":"layout-shader","uniforms":{},"textures":{}}
      }
    })json")
                                      .value();
    const jsoncons::json request = jsoncons::json::object({
        {"project", std::move(project)},
        {"projectRoot", project_root.generic_string()},
        {"shaderMaterialMetadata", shader_materials},
        {"spec",
         jsoncons::json::object(
             {{"schema", "noveltea.editor.playback"},
              {"version", 1},
              {"id", "ui-layout-signal"},
              {"steps",
               jsoncons::json::array(
                   {jsoncons::json::object(
                        {{"index", 0},
                         {"input",
                          jsoncons::json::object({{"type", "ui-click"},
                                                  {"documentId", "layout:stateful-overlay"},
                                                  {"selector", "#confirm"}})},
                         {"expectations",
                          jsoncons::json::array(
                              {jsoncons::json::object({{"id", "signal-mutated-count"},
                                                       {"type", "property"},
                                                       {"operator", "eq"},
                                                       {"scope", "global"},
                                                       {"ownerId", ""},
                                                       {"propertyId", "count"},
                                                       {"value", 7}}),
                               jsoncons::json::object({{"id", "confirm-present"},
                                                       {"type", "ui-element"},
                                                       {"operator", "present"},
                                                       {"documentId", "layout:stateful-overlay"},
                                                       {"selector", "#confirm"},
                                                       {"field", "present"},
                                                       {"value", true}}),
                               jsoncons::json::object({{"id", "confirm-visible"},
                                                       {"type", "ui-element"},
                                                       {"operator", "eq"},
                                                       {"documentId", "layout:stateful-overlay"},
                                                       {"selector", "#confirm"},
                                                       {"field", "visible"},
                                                       {"value", true}})})}}),
                    jsoncons::json::object(
                        {{"index", 1},
                         {"input", jsoncons::json::object({{"type", "continue"}})},
                         {"expectations", jsoncons::json::array()}})})},
              {"finalExpectations", jsoncons::json::array()}})},
    });

    const auto result = noveltea::tooling::run_ui_test(noveltea::core::json_access::dump(request));
    INFO(result.response_json);
    REQUIRE(result.exit_code == 0);
    const auto response = noveltea::core::json_access::parse(result.response_json).value();

    INFO(noveltea::core::json_access::dump_pretty(response, 2));
    REQUIRE(noveltea::core::json_access::value_or(response, "ok", false));
    REQUIRE(response.contains("report"));
    CHECK(response["report"]["passed"] == true);
    REQUIRE(response["report"]["steps"].size() == 2);
    CHECK(response["report"]["steps"][0]["handled"] == true);
    REQUIRE(response["report"]["steps"][0]["expectations"].size() == 3);
    CHECK(response["report"]["steps"][0]["expectations"][0]["passed"] == true);
    CHECK(response["report"]["steps"][0]["expectations"][1]["passed"] == true);
    CHECK(response["report"]["steps"][0]["expectations"][2]["passed"] == true);
    CHECK(response["report"]["steps"][1]["handled"] == true);
}
