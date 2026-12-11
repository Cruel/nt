#include "tooling_native.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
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

nlohmann::json load_minimal_compiled_project()
{
    const auto path = std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                      "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream stream(path);
    REQUIRE(stream.good());
    return nlohmann::json::parse(stream);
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

nlohmann::json run_playback_steps(nlohmann::json project, nlohmann::json steps,
                                  nlohmann::json final_expectations = nlohmann::json::array(),
                                  const std::filesystem::path& fixture_root = {})
{
    ProjectRootFixture project_root;
    const nlohmann::json request = {
        {"project", std::move(project)},
        {"projectRoot", (fixture_root.empty() ? project_root.root() : fixture_root).string()},
        {"spec",
         {{"schema", "noveltea.editor.playback"},
          {"version", 1},
          {"id", "expectations"},
          {"steps", std::move(steps)},
          {"finalExpectations", std::move(final_expectations)}}},
    };
    const auto result = noveltea::tooling::run_headless_test(request.dump());
    INFO(result.response_json);
    REQUIRE(result.exit_code == 0);
    const auto response = nlohmann::json::parse(result.response_json, nullptr, false);
    REQUIRE_FALSE(response.is_discarded());
    INFO(response.dump());
    REQUIRE(response.value("ok", false));
    REQUIRE(response.contains("report"));
    return response["report"];
}

nlohmann::json run_playback(nlohmann::json step_expectations,
                            nlohmann::json final_expectations = nlohmann::json::array())
{
    return run_playback_steps(
        load_minimal_compiled_project(),
        nlohmann::json::array({{{"index", 0},
                                {"input", {{"type", "advance-time"}, {"microseconds", 0}}},
                                {"expectations", std::move(step_expectations)}}}),
        std::move(final_expectations));
}

} // namespace

TEST_CASE("audio playback protocol rejects malformed assertion operands", "[audio-expectations]")
{
    using noveltea::core::editor::decode_editor_playback;
    const auto invalid = nlohmann::json::parse(R"json([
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
    ])json");
    for (const auto& expectation : invalid) {
        INFO(expectation.dump());
        const nlohmann::json spec{{"schema", "noveltea.editor.playback"},
                                  {"version", 1},
                                  {"id", "invalid"},
                                  {"steps", nlohmann::json::array()},
                                  {"finalExpectations", nlohmann::json::array({expectation})}};
        CHECK_FALSE(decode_editor_playback(spec));
    }
}

TEST_CASE("headless audio expectations observe absent filters and desired loops",
          "[audio-expectations]")
{
    const auto expectations = nlohmann::json::parse(R"json([
        {"id":"no-filter","type":"expect-audio-filter","operator":"eq",
         "target":{"kind":"bus","purpose":"music"},"filterKind":"any","absent":true},
        {"id":"no-loop","type":"expect-desired-audio","operator":"eq",
         "instanceOwner":{"kind":"session"},"instanceId":"radio","absent":true},
        {"id":"missing-filter","type":"expect-audio-filter","operator":"eq",
         "target":{"kind":"bus","purpose":"music"},"filterKind":"low-pass",
         "absent":false,"cutoffHz":500,"order":2,"wet":1},
        {"id":"missing-loop","type":"expect-desired-audio","operator":"eq",
         "instanceId":"background-music","absent":false,"asset":"music","purpose":"music"}
    ])json");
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
    auto locale = project["localization"]["locales"][0];
    locale["locale"] = "fr";
    locale["displayName"] = "French";
    locale["nativeName"] = "French";
    locale["parentLocale"] = "en";
    project["localization"]["locales"].push_back(locale);
    auto catalog = project["localization"]["catalogs"][0];
    catalog["locale"] = "fr";
    project["localization"]["catalogs"].push_back(catalog);
    project["resources"]["assets"] = nlohmann::json::parse(R"json([
      {"id":"radio","kind":"audio","path":"assets/base.wav","aliases":[],
       "audioLoop":{"startMs":125,"endMs":1500},
       "localized":[{"locale":"fr","state":"variant","asset":{"kind":"asset","id":"radio-fr"}}]},
      {"id":"radio-fr","kind":"audio","path":"assets/localized.wav","aliases":[],
       "audioLoop":{"startMs":250,"endMs":2500}}
    ])json");
    project["entrypoint"] = {{"kind", "scene"}, {"scene", {{"kind", "scene"}, {"id", "opening"}}}};
    auto event = [](nlohmann::json instruction) {
        return nlohmann::json{
            {"id", instruction["id"]},
            {"timeline", {{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}}},
            {"completionDependencies", nlohmann::json::array()},
            {"instruction", std::move(instruction)}};
    };
    auto loop = nlohmann::json::parse(R"json({
      "id":"session-loop","kind":"audio-cue","action":"play","purpose":"ambience",
      "lifetime":"desired-loop","owner":"runtime-session","instanceId":"radio",
      "replacementGroup":null,"asset":{"kind":"asset","id":"radio"},"fadeMs":0,
      "gain":1.0,"pan":0.0,"panSource":null,"pausePolicy":"gameplay","causality":"causal",
      "synchronized":false,"skipBehavior":"stop","waitForCompletion":false
    })json");
    auto scoped = loop;
    scoped["id"] = "scene-loop";
    scoped["owner"] = "invocation";
    scoped["loopRange"] = "full";
    auto filter = nlohmann::json::parse(R"json({
      "id":"session-filter","kind":"audio-filter","owner":"runtime-session","action":"upsert",
      "target":{"kind":"bus","purpose":"ambience"},"filterKind":"low-pass",
      "params":{"cutoffHz":800,"order":2,"wet":1},"fadeMs":0
    })json");
    auto overlay = filter;
    overlay["id"] = "scene-filter";
    overlay["owner"] = "invocation";
    overlay["params"]["cutoffHz"] = 400;
    const auto hold = nlohmann::json::parse(R"json({
      "id":"hold","kind":"show-text","speaker":null,"autosaveSafePoint":false,"wait":"input",
      "text":{"markup":"plain","source":{"kind":"inline","text":"Hold"}}
    })json");
    auto clear = overlay;
    clear["id"] = "clear-filter";
    clear["action"] = "remove";
    clear["params"] = nullptr;
    auto hold2 = hold;
    hold2["id"] = "hold-again";
    auto scene = nlohmann::json::parse(R"json({
      "id":"opening","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
      "inputs":[],"outcomes":[],"stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
      "program":{"events":[]},"terminal":{"kind":"complete-game"}
    })json");
    for (const auto& instruction : {loop, scoped, filter, overlay, hold, clear, hold2})
        scene["program"]["events"].push_back(event(instruction));
    project["definitions"]["scenes"] = nlohmann::json::array({scene});
    auto expectations = nlohmann::json::parse(R"json([
      {"id":"winner","type":"expect-audio-filter","operator":"eq",
       "target":{"kind":"bus","purpose":"ambience"},"filterKind":"low-pass","absent":false,
       "cutoffHz":400,"order":2,"wet":1,"declaringOwner":{"kind":"scene","scene":"opening"}},
      {"id":"session","type":"expect-desired-audio","operator":"eq",
       "instanceOwner":{"kind":"session"},"instanceId":"radio","absent":false,
       "asset":"radio","purpose":"ambience","loopRange":{"startMs":125,"endMs":1500}},
      {"id":"scene","type":"expect-desired-audio","operator":"eq",
       "instanceOwner":{"kind":"scene","scene":"opening"},"instanceId":"radio","absent":false,
       "asset":"radio","purpose":"ambience","loopRange":"full"}
    ])json");
    auto localized = expectations;
    localized[1]["loopRange"] = {{"startMs", 250}, {"endMs", 2500}};
    auto fallback = localized;
    fallback[0]["cutoffHz"] = 800;
    fallback[0]["declaringOwner"] = {{"kind", "session"}};
    auto wrong = localized;
    wrong[0]["cutoffHz"] = 999;
    wrong[1]["loopRange"] = "full";
    nlohmann::json steps = nlohmann::json::array();
    auto step = [&](nlohmann::json input, const nlohmann::json& expected) {
        steps.push_back(
            {{"index", steps.size()}, {"input", std::move(input)}, {"expectations", expected}});
    };
    step({{"type", "advance-time"}, {"microseconds", 0}}, expectations);
    step({{"type", "set-text-locale"}, {"locale", "fr"}}, localized);
    step({{"type", "quick-save"}}, localized);
    step({{"type", "continue"}}, fallback);
    step({{"type", "quick-load"}}, localized);
    step({{"type", "advance-time"}, {"microseconds", 0}}, wrong);
    const auto report = run_playback_steps(project, steps, localized, fixture.root());
    INFO(report.dump());
    REQUIRE(report["steps"].size() == steps.size());
    for (std::size_t i = 0; i < 5; ++i) {
        CHECK(report["steps"][i]["handled"] == true);
        for (const auto& result : report["steps"][i]["expectations"])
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
    project["resources"]["assets"] = nlohmann::json::parse(R"json([
      {"id":"radio","kind":"audio","path":"assets/radio.wav","aliases":[]}
    ])json");
    project["settings"]["rollback"] = {{"enabled", true}};
    auto& rooms = project["definitions"]["rooms"];
    auto hall = rooms.front();
    hall["id"] = "hall";
    project["roomStageMounts"]["hall"] = nlohmann::json::array();
    rooms.front()["exits"] = nlohmann::json::parse(R"json([{
      "id":"north","direction":"north","condition":{"kind":"always"},
      "label":{"markup":"plain","source":{"kind":"inline","text":"North"}},
      "onRejected":[],"target":{"kind":"room","id":"hall"},"transition":null
    }])json");
    rooms.front()["lifecycle"]["afterEnter"] =
        nlohmann::json::array({{{"id", "seed"}, {"kind", "run-lua"}, {"source", R"lua(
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
        )lua"}},
                               {{"id", "call"},
                                {"kind", "call-scene"},
                                {"scene", {{"kind", "scene"}, {"id", "opening"}}}}});
    rooms.push_back(std::move(hall));
    auto event = [](nlohmann::json instruction) {
        return nlohmann::json{
            {"id", instruction["id"]},
            {"timeline", {{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}}},
            {"completionDependencies", nlohmann::json::array()},
            {"instruction", std::move(instruction)}};
    };
    auto instructions = nlohmann::json::parse(R"json([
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
    ])json");
    auto scene = nlohmann::json::parse(R"json({
      "id":"opening","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
      "inputs":[],"outcomes":[],"stage":{"kind":"inherited"},
      "program":{"events":[]},"terminal":{"kind":"return","outcome":null}
    })json");
    for (const auto& instruction : instructions)
        scene["program"]["events"].push_back(event(instruction));
    project["definitions"]["scenes"] = nlohmann::json::array({scene});
    project["definitions"]["dialogues"] = nlohmann::json::parse(R"json([{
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
    }])json");
    const auto winner = [](nlohmann::json owner, int cutoff) {
        return nlohmann::json{{"id", "winner"},
                              {"type", "expect-audio-filter"},
                              {"operator", "eq"},
                              {"target", {{"kind", "bus"}, {"purpose", "ambience"}}},
                              {"filterKind", "low-pass"},
                              {"absent", false},
                              {"cutoffHz", cutoff},
                              {"order", 2},
                              {"wet", 1},
                              {"declaringOwner", std::move(owner)}};
    };
    const auto scene_filter = winner({{"kind", "scene"}, {"scene", "opening"}}, 400);
    const auto dialogue_filter = winner({{"kind", "dialogue"}, {"dialogue", "intro"}}, 200);
    const auto current_filter = winner({{"kind", "current-room"}}, 600);
    const auto named_filter = winner({{"kind", "named-room"}, {"room", "start"}}, 800);
    const auto session_filter = winner({{"kind", "session"}}, 1000);
    const auto room_audio = nlohmann::json::parse(R"json([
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
    ])json");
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
    nlohmann::json steps = nlohmann::json::array();
    auto step = [&](nlohmann::json input, const nlohmann::json& expected, bool in_hall = false) {
        auto observations = in_hall ? hall_audio : room_audio;
        observations.push_back(expected);
        steps.push_back({{"index", steps.size()},
                         {"input", std::move(input)},
                         {"expectations", std::move(observations)}});
    };
    step({{"type", "advance-time"}, {"microseconds", 0}}, scene_filter);
    step({{"type", "continue"}}, scene_filter);
    step({{"type", "continue"}}, dialogue_filter);
    step({{"type", "continue"}}, scene_filter);
    step({{"type", "continue"}}, current_filter);
    step({{"type", "continue"}}, named_filter);
    step({{"type", "continue"}}, named_filter);
    step({{"type", "navigate"}, {"exit", "north"}}, session_filter, true);
    step({{"type", "rollback"}}, named_filter);
    step({{"type", "rollforward"}}, session_filter, true);
    const auto report = run_playback_steps(project, steps, nlohmann::json::array(), fixture.root());
    INFO(report.dump());
    REQUIRE(report["steps"].size() == steps.size());
    for (const auto& entry : report["steps"]) {
        CHECK(entry["handled"] == true);
        for (const auto& expectation : entry["expectations"])
            CHECK(expectation["passed"] == true);
    }
    CHECK(report["passed"] == true);
}

TEST_CASE("headless player-loop uses isolated profile state and rejects mixed seeds atomically",
          "[player-loop]")
{
    auto project = load_minimal_compiled_project();
    project["unlocks"] = {{"ending", {{"kind", "ending"}}}};
    project["profileProperties"] = {
        {"count",
         {{"type", "integer"}, {"nullable", false}, {"hasDefault", true}, {"defaultValue", 0}}}};
    const auto steps = nlohmann::json::parse(R"json([
      {"index":0,"input":{"type":"set-profile-state","properties":{"count":2}},
       "expectations":[{"id":"seeded","type":"expect-profile-property","operator":"eq","propertyId":"count","value":2}]},
      {"index":1,"input":{"type":"advance-time","microseconds":0},"expectations":[]},
      {"index":2,"input":{"type":"set-profile-state","unlocks":["ending"],"properties":{"count":"invalid"}},
       "expectations":[{"id":"unchanged","type":"expect-profile-property","operator":"eq","propertyId":"count","value":2},
                       {"id":"not-unlocked","type":"expect-profile-unlocked","operator":"eq","unlockId":"ending","unlocked":false}]},
      {"index":3,"input":{"type":"set-profile-state","unlocks":["ending"],"properties":{"count":3}},
       "expectations":[{"id":"updated","type":"expect-profile-property","operator":"eq","propertyId":"count","value":3},
                       {"id":"unlocked","type":"expect-profile-unlocked","operator":"eq","unlockId":"ending"}]}
    ])json");
    const auto report = run_playback_steps(project, steps);
    REQUIRE(report["steps"].size() == 4);
    CHECK(report["passed"] == false);
    CHECK(report["steps"][0]["handled"] == true);
    CHECK(report["steps"][2]["handled"] == false);
    CHECK_FALSE(report["steps"][2]["diagnostics"].empty());
    CHECK(report["steps"][3]["handled"] == true);
    for (const auto& step : report["steps"])
        for (const auto& expectation : step["expectations"])
            CHECK(expectation["passed"] == true);

    const auto fresh =
        run_playback_steps(project, nlohmann::json::array(), nlohmann::json::parse(R"json([
          {"id":"default","type":"expect-profile-property","operator":"eq","propertyId":"count","value":0},
          {"id":"locked","type":"expect-profile-unlocked","operator":"eq","unlockId":"ending","unlocked":false}
        ])json"));
    CHECK(fresh["passed"] == true);
}

TEST_CASE("headless player-loop clamps unavailable history and rejects an empty quicksave",
          "[player-loop]")
{
    auto project = load_minimal_compiled_project();
    project["settings"]["rollback"] = {{"enabled", false}};
    const auto steps = nlohmann::json::parse(R"json([
      {"index":0,"input":{"type":"rollback","clamp":true},"expectations":[
        {"id":"disabled","type":"expect-rollback-available","operator":"eq","canRollback":false,
         "canRollforward":false,"rollbackDepth":0,"rollforwardDepth":0}]},
      {"index":1,"input":{"type":"rollforward","clamp":true},"expectations":[]},
      {"index":2,"input":{"type":"rollback"},"expectations":[]},
      {"index":3,"input":{"type":"quick-load"},"expectations":[]},
      {"index":4,"input":{"type":"set-voice-locale","locale":null},"expectations":[]},
      {"index":5,"input":{"type":"set-voice-locale","locale":"undeclared"},"expectations":[]}
    ])json");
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
    auto hall = rooms.front();
    hall["id"] = "hall";
    hall["exits"] = nlohmann::json::parse(R"json([{
      "id":"south-exit","condition":{"kind":"always"},"direction":"south",
      "label":{"markup":"plain","source":{"kind":"inline","text":"South"}},
      "onRejected":[],"target":{"kind":"room","id":"start"},"transition":null
    }])json");
    rooms.front()["exits"] = nlohmann::json::parse(R"json([{
      "id":"north-exit","condition":{"kind":"always"},"direction":"north",
      "label":{"markup":"plain","source":{"kind":"inline","text":"North"}},
      "onRejected":[],"target":{"kind":"room","id":"hall"},"transition":null
    }])json");
    rooms.push_back(std::move(hall));
    project["roomStageMounts"]["hall"] = nlohmann::json::array();
    SECTION("structured rollback and rollforward preserve the timeline")
    {
        const auto steps = nlohmann::json::parse(R"json([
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
        ])json");
        const auto report = run_playback_steps(project, steps);
        INFO(report.dump());
        CHECK(report["passed"] == false);
        REQUIRE(report["steps"].size() == 5);
        CHECK(report["steps"][1]["handled"] == false);
        CHECK(report["steps"][1]["stepsApplied"] == 0);
        CHECK(report["steps"][2]["stepsApplied"] == 1);
        CHECK(report["steps"][3]["stepsApplied"] == 1);
        CHECK(report["steps"][4]["stepsApplied"] == 0);
        for (const auto& step : report["steps"])
            for (const auto& expectation : step["expectations"])
                CHECK(expectation["passed"] == true);
    }
    SECTION("quicksave restores with Project rollback disabled")
    {
        project["settings"]["rollback"] = {{"enabled", false}};
        const auto report = run_playback_steps(project, nlohmann::json::parse(R"json([
          {"index":0,"input":{"type":"quick-save"},"expectations":[]},
          {"index":1,"input":{"type":"navigate","exit":"north-exit"},"expectations":[]},
          {"index":2,"input":{"type":"quick-load"},"expectations":[
            {"id":"restored","type":"current-room","operator":"eq","roomId":"start"},
            {"id":"disabled","type":"expect-rollback-available","operator":"eq","canRollback":false,
             "canRollforward":false,"rollbackDepth":0,"rollforwardDepth":0}]}
        ])json"));
        INFO(report.dump());
        CHECK(report["passed"] == true);
        CHECK(report["steps"][0]["handled"] == true);
        CHECK(report["steps"][2]["handled"] == true);
    }
    SECTION("ordinary tests never attempt rollback snapshot capture")
    {
        // A one-byte budget cannot hold any checkpoint: requesting capture
        // produces a warning, while ordinary runs must never produce it.
        project["settings"]["rollback"] = {{"enabled", true}, {"memoryBudgetBytes", 1}};
        const auto steps = nlohmann::json::parse(R"json([
          {"index":0,"input":{"type":"navigate","exit":"north-exit"},"expectations":[]}
        ])json");
        auto final = nlohmann::json::parse(R"json([
          {"id":"no-capture","type":"diagnostic","operator":"absent","code":"rollback.checkpoint_budget_exceeded"}
        ])json");
        CHECK(run_playback_steps(project, steps, final)["passed"] == true);
        final[0]["operator"] = "present";
        final.push_back({{"id", "history"},
                         {"type", "expect-rollback-available"},
                         {"operator", "eq"},
                         {"canRollback", false},
                         {"canRollforward", false}});
        const auto active = run_playback_steps(project, steps, final);
        INFO(active.dump());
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
    project["unlocks"] = {{"ending", {{"kind", "ending"}}}};
    project["profileProperties"] = {
        {"count",
         {{"type", "integer"}, {"nullable", false}, {"hasDefault", true}, {"defaultValue", 0}}}};
    project["entrypoint"] = {{"kind", "scene"}, {"scene", {{"kind", "scene"}, {"id", "opening"}}}};
    project["definitions"]["scenes"] = nlohmann::json::parse(R"json([{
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
    }])json");
    const auto steps = nlohmann::json::parse(R"json([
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
    ])json");
    const auto recorded = run_playback_steps(project, steps);
    INFO(recorded.dump());
    REQUIRE(recorded["passed"] == true);
    const auto replayed = run_playback_steps(project, steps);
    CHECK(replayed == recorded);
    const auto fresh =
        run_playback_steps(project, nlohmann::json::array(), nlohmann::json::parse(R"json([
      {"id":"ordinary","type":"expect-profile-property","operator":"eq","propertyId":"count","value":1},
      {"id":"not-seeded","type":"expect-seen","operator":"eq","target":{"kind":"scene-choice","recordId":"opening","stepId":"first","optionId":"yes"},"seen":false}
    ])json"));
    INFO(fresh.dump());
    CHECK(fresh["passed"] == true);
}

TEST_CASE("headless player-loop resolves Dialogue line aliases and choice identities atomically",
          "[player-loop]")
{
    auto project = load_minimal_compiled_project();
    project["entrypoint"] = {{"kind", "dialogue"},
                             {"dialogue", {{"kind", "dialogue"}, {"id", "opening"}}}};
    project["unlocks"] = {{"ending", {{"kind", "ending"}}}};
    project["definitions"]["dialogues"] = nlohmann::json::parse(R"json([{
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
    }])json");
    const auto steps = nlohmann::json::parse(R"json([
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
    ])json");
    const auto report = run_playback_steps(project, steps);
    INFO(report.dump());
    CHECK(report["passed"] == false);
    REQUIRE(report["steps"].size() == 5);
    CHECK(report["steps"][0]["handled"] == true);
    CHECK(report["steps"][1]["handled"] == false);
    CHECK(report["steps"][1]["diagnostics"][0]["code"] == "profile.invalid_seen_target");
    CHECK(report["steps"][3]["handled"] == true);
    CHECK(report["steps"][4]["handled"] == true);
    for (const auto& step : report["steps"])
        for (const auto& expectation : step["expectations"])
            CHECK(expectation["passed"] == true);
}

TEST_CASE("headless player-loop accepts explicit seenKey on dialogue and scene choices",
          "[player-loop]")
{
    auto project = load_minimal_compiled_project();
    project["entrypoint"] = {{"kind", "dialogue"},
                             {"dialogue", {{"kind", "dialogue"}, {"id", "opening"}}}};
    project["definitions"]["dialogues"] = nlohmann::json::parse(R"json([{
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
    }])json");
    project["definitions"]["scenes"] = nlohmann::json::parse(R"json([{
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
    }])json");
    const auto steps = nlohmann::json::parse(R"json([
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
    ])json");
    const auto report = run_playback_steps(project, steps);
    INFO(report.dump());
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
    project["localization"]["audioLocales"] = nlohmann::json::array({"ja"});
    project["resources"]["assets"] = nlohmann::json::parse(R"json([
      {"id":"voice-line","kind":"audio","path":"assets/voice_en.ogg","aliases":[],
       "localized":[{"locale":"ja","state":"variant","asset":{"kind":"asset","id":"voice-line-ja"}}]},
      {"id":"voice-line-ja","kind":"audio","path":"assets/voice_ja_missing.ogg","aliases":[]}
    ])json");
    project["entrypoint"] = {{"kind", "scene"}, {"scene", {{"kind", "scene"}, {"id", "voice"}}}};
    project["definitions"]["scenes"] = nlohmann::json::parse(R"json([{
      "id":"voice","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
      "inputs":[],"outcomes":[],"stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
      "program":{"events":[
        {"id":"say","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{
          "id":"say","kind":"audio-cue","action":"play","purpose":"voice",
          "lifetime":"one-shot","owner":"invocation","instanceId":null,"replacementGroup":null,
          "asset":{"kind":"asset","id":"voice-line"},"fadeMs":0,"gain":1.0,"pan":0.0,
          "panSource":null,"pausePolicy":"gameplay","causality":"causal","synchronized":false,
          "skipBehavior":"suppress","waitForCompletion":false}},
        {"id":"hold","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{
          "id":"hold","kind":"show-text","speaker":null,"autosaveSafePoint":false,"wait":"input",
          "text":{"markup":"plain","source":{"kind":"inline","text":"Spoken"}}}}
      ]},"terminal":{"kind":"complete-game"}
    }])json");

    const auto run_with_voice = [&](nlohmann::json voice_locale) {
        const nlohmann::json request = {
            {"project", project},
            {"projectRoot", project_root.root().string()},
            {"spec",
             {{"schema", "noveltea.editor.playback"},
              {"version", 1},
              {"id", "voice-locale"},
              {"steps",
               nlohmann::json::array({
                   {{"index", 0},
                    {"input", {{"type", "set-voice-locale"}, {"locale", std::move(voice_locale)}}},
                    {"expectations", nlohmann::json::array()}},
               })},
              {"finalExpectations", nlohmann::json::array()}}},
        };
        const auto result = noveltea::tooling::run_headless_test(request.dump());
        INFO(result.response_json);
        REQUIRE(result.exit_code == 0);
        const auto response = nlohmann::json::parse(result.response_json, nullptr, false);
        REQUIRE(response.value("ok", false));
        return response["report"];
    };

    const auto en_report = run_with_voice(nullptr);
    INFO(en_report.dump());
    CHECK(en_report["passed"] == true);

    const auto ja_report = run_with_voice("ja");
    INFO(ja_report.dump());
    CHECK(ja_report["passed"] == false);
}

TEST_CASE("native semantic playback evaluates typed expectations after a settled step")
{
    const auto report = run_playback(nlohmann::json::array(
        {{{"id", "room"}, {"type", "current-room"}, {"operator", "eq"}, {"roomId", "start"}},
         {{"id", "no-error"},
          {"type", "diagnostic"},
          {"operator", "absent"},
          {"code", "runtime.synthetic"}}}));

    CHECK(report["passed"] == true);
    REQUIRE(report["steps"].size() == 1);
    REQUIRE(report["steps"][0]["expectations"].size() == 2);
    CHECK(report["steps"][0]["expectations"][0]["id"] == "room");
    CHECK(report["steps"][0]["expectations"][0]["passed"] == true);
    CHECK(report["steps"][0]["expectations"][1]["passed"] == true);
}

TEST_CASE("native semantic playback reports failed step and final expectations deterministically")
{
    const auto report = run_playback(nlohmann::json::array({{{"id", "wrong-room"},
                                                             {"type", "current-room"},
                                                             {"operator", "eq"},
                                                             {"roomId", "elsewhere"}}}),
                                     nlohmann::json::array({{{"id", "final-room"},
                                                             {"type", "current-room"},
                                                             {"operator", "eq"},
                                                             {"roomId", "elsewhere"}}}));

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
    room["features"].push_back(nlohmann::json::parse(R"({
        "id":"door","label":"Door","inventories":[],"properties":[],
        "propertyAssignments":[],"traits":[]
    })"));
    project["stages"][0]["nodes"].push_back(nlohmann::json::parse(R"({
        "id":"door",
        "inputRegions":[{"id":"door","shape":"rect",
            "rect":{"x":1922,"y":500,"width":20,"height":50},"hitTolerance":5}]
    })"));
    project["roomStageMounts"]["start"][0]["regionBindings"] = nlohmann::json::parse(R"([
        {"node":{"compositionInstances":[],"terminal":["door"]},
         "regionId":"door","target":{"kind":"owner-feature","featureId":"door"}}
    ])");
    const auto expectation = nlohmann::json::parse(R"({
        "id":"door-clickable","type":"spatial-clickable","operator":"present",
        "targetKind":"room-feature","targetId":"door","roomId":"start"
    })");
    auto spec = nlohmann::json::parse(R"({
        "schema":"noveltea.editor.playback","version":1,"id":"spatial",
        "steps":[{"index":0,"input":{"type":"advance-time","microseconds":0},
                  "expectations":[]},
                 {"index":1,"input":{"type":"open-verb-menu",
                    "subject":{"kind":"feature","ownerKind":"room","ownerId":"start","featureId":"door"}},
                  "verifyClickable":true,"expectations":[]}],
        "finalExpectations":[]
    })");
    spec["steps"][0]["expectations"].push_back(expectation);
    const auto run = [&](bool sweep = false) {
        const nlohmann::json request{{"project", project},
                                     {"projectRoot", root.root().string()},
                                     {"spec", spec},
                                     {"verifySpatial", sweep}};
        const auto result = noveltea::tooling::run_headless_test(request.dump());
        INFO(result.response_json);
        REQUIRE(result.exit_code == 0);
        const auto response = nlohmann::json::parse(result.response_json);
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
    target["controller"] = {{"script", {{"kind", "script"}, {"id", "bootstrap"}}}};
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
    const auto passing_spec = nlohmann::json{{"schema", "noveltea.editor.playback"},
                                             {"version", 1},
                                             {"id", "z-pass"},
                                             {"steps", nlohmann::json::array()},
                                             {"finalExpectations", nlohmann::json::array()}};
    auto failing_spec = passing_spec;
    failing_spec["id"] = "a-fail";
    failing_spec["finalExpectations"] = nlohmann::json::array({{{"id", "wrong-room"},
                                                                {"type", "current-room"},
                                                                {"operator", "eq"},
                                                                {"roomId", "elsewhere"}}});
    ProjectRootFixture project_root;
    const nlohmann::json request = {
        {"project", load_minimal_compiled_project()},
        {"projectRoot", project_root.root().string()},
        {"catalog",
         {{"schema", "noveltea.runtime-test-catalog"},
          {"entries", nlohmann::json::array(
                          {{{"id", "z-pass"},
                            {"status", "runnable"},
                            {"runner", "runtime"},
                            {"spec", passing_spec}},
                           {{"id", "m-error"},
                            {"status", "runnable"},
                            {"runner", "runtime"},
                            {"spec", nlohmann::json::object()}},
                           {{"id", "b-blocked"},
                            {"status", "blocked"},
                            {"diagnostics", nlohmann::json::array({{{"severity", "error"},
                                                                    {"path", "/tests/b-blocked"},
                                                                    {"message", "Not ready."}}})}},
                           {{"id", "a-fail"},
                            {"status", "runnable"},
                            {"runner", "runtime"},
                            {"spec", failing_spec}}})}}}};

    const auto result = noveltea::tooling::run_test_suite(request.dump());
    REQUIRE(result.exit_code == 0);
    const auto response = nlohmann::json::parse(result.response_json);
    REQUIRE(response["ok"] == true);
    CHECK(response["success"] == false);
    const auto& report = response["report"];
    CHECK(report["counts"] ==
          nlohmann::json{{"total", 4}, {"passed", 1}, {"failed", 1}, {"blocked", 1}, {"error", 1}});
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
    const nlohmann::json shader_materials = {
        {"schema", "noveltea.shader-materials"},
        {"shaders",
         {{"preset-engine2d",
           {{"display_name", "Preset Engine2D"},
            {"interface_contract", "noveltea.material-preset:engine-2d:1"},
            {"interface_fingerprint",
             "sha256:49111ad3e9c928953f510a57100419f761118d42f65bafe1786d56a858ae74b9"},
            {"roles", nlohmann::json::array({"engine-2d"})},
            {"role_bindings", nlohmann::json::object()},
            {"stages",
             {{"vertex",
               {{"compiled",
                 {{"glsl-330", {{"runtimePath", "system:/shaders/bgfx/glsl-330/quad.vs.bin"}}},
                  {"metal", {{"runtimePath", "system:/shaders/bgfx/metal/quad.vs.bin"}}}}}}},
              {"fragment",
               {{"compiled",
                 {{"glsl-330", {{"runtimePath", "system:/shaders/bgfx/glsl-330/quad.fs.bin"}}},
                  {"metal", {{"runtimePath", "system:/shaders/bgfx/metal/quad.fs.bin"}}}}}}}}},
            {"uniforms", nlohmann::json::object()},
            {"samplers", nlohmann::json::object()}}}}},
        {"materials",
         {{"preset-material",
           {{"display_name", "Preset Material"},
            {"role", "engine-2d"},
            {"shader", "preset-engine2d"},
            {"uniforms", nlohmann::json::object()},
            {"textures", nlohmann::json::object()}}}}},
    };
    const nlohmann::json spec = {{"schema", "noveltea.editor.playback"},
                                 {"version", 1},
                                 {"id", "system-preset"},
                                 {"steps", nlohmann::json::array()},
                                 {"finalExpectations", nlohmann::json::array()}};
    const nlohmann::json request = {{"project", load_minimal_compiled_project()},
                                    {"projectRoot", project_root.root().string()},
                                    {"shaderMaterialMetadata", shader_materials},
                                    {"shaderVariants", nlohmann::json::array({"glsl-330"})},
                                    {"catalog",
                                     {{"schema", "noveltea.runtime-test-catalog"},
                                      {"entries", nlohmann::json::array({{{"id", "system-preset"},
                                                                          {"status", "runnable"},
                                                                          {"runner", "runtime"},
                                                                          {"spec", spec}}})}}}};

    const auto result = noveltea::tooling::run_test_suite(request.dump());
    INFO(result.response_json);
    REQUIRE(result.exit_code == 0);
    const auto response = nlohmann::json::parse(result.response_json);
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
    const nlohmann::json request = {
        {"project", load_minimal_compiled_project()},
        {"projectRoot", project_root.root().string()},
        {"catalog",
         {{"schema", "noveltea.runtime-test-catalog"},
          {"entries",
           nlohmann::json::array({{{"id", "ui-error"},
                                   {"status", "runnable"},
                                   {"runner", "runtime-ui"},
                                   {"spec",
                                    {{"schema", "noveltea.editor.playback"},
                                     {"version", 1},
                                     {"id", "ui-error"},
                                     {"steps", nlohmann::json::array()},
                                     {"finalExpectations", nlohmann::json::array()}}}}})}}}};

    const auto result = noveltea::tooling::run_test_suite(request.dump());
    REQUIRE(result.exit_code == 0);
    const auto response = nlohmann::json::parse(result.response_json);
    REQUIRE(response["ok"] == true);
    REQUIRE(response["report"]["entries"].size() == 1);
    const auto& entry = response["report"]["entries"][0];
    CHECK(entry["status"] == "error");
    REQUIRE(entry["diagnostics"].size() == 1);
    CHECK(entry["diagnostics"][0]["message"].get<std::string>().find(
              "Runtime UI Test runner did not produce a response") != std::string::npos);
    CHECK(entry["diagnostics"][0]["message"].get<std::string>().find("status") !=
          std::string::npos);
    CHECK(entry["diagnostics"][0]["message"].get<std::string>().find("Evidence retained at") !=
          std::string::npos);
    CHECK(entry["diagnostics"][0]["message"].get<std::string>().find("runner.log") !=
          std::string::npos);
}

TEST_CASE("native test suite treats blocked-only and empty catalogs as successful")
{
    ProjectRootFixture project_root;
    for (const auto& entries : std::vector<nlohmann::json>{
             nlohmann::json::array(),
             nlohmann::json::array(
                 {{{"id", "blocked"},
                   {"status", "blocked"},
                   {"diagnostics", nlohmann::json::array({{{"severity", "error"},
                                                           {"path", "/tests/blocked"},
                                                           {"message", "Not ready."}}})}}})}) {
        const nlohmann::json request = {
            {"project", load_minimal_compiled_project()},
            {"projectRoot", project_root.root().string()},
            {"catalog", {{"schema", "noveltea.runtime-test-catalog"}, {"entries", entries}}}};
        const auto result = noveltea::tooling::run_test_suite(request.dump());
        REQUIRE(result.exit_code == 0);
        const auto response = nlohmann::json::parse(result.response_json);
        CHECK(response["ok"] == true);
        CHECK(response["success"] == true);
        CHECK(response["report"]["counts"]["failed"] == 0);
        CHECK(response["report"]["counts"]["error"] == 0);
    }
}

TEST_CASE("native test suite reports invalid compiled project as a suite-level failure")
{
    const nlohmann::json request = {
        {"project", nlohmann::json::object()},
        {"catalog",
         {{"schema", "noveltea.runtime-test-catalog"}, {"entries", nlohmann::json::array()}}}};
    const auto result = noveltea::tooling::run_test_suite(request.dump());
    CHECK(result.exit_code == 1);
    const auto response = nlohmann::json::parse(result.response_json);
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
        return nlohmann::json{
            {"display_name", label},
            {"interface_contract", "noveltea.material-preset:engine-2d:1"},
            {"interface_fingerprint",
             "sha256:49111ad3e9c928953f510a57100419f761118d42f65bafe1786d56a858ae74b9"},
            {"roles", nlohmann::json::array({"engine-2d"})},
            {"role_bindings", nlohmann::json::object()},
            {"stages",
             {{"vertex",
               {{"compiled",
                 {{"glsl-330",
                   {{"runtimePath", "project:/shaders/derived/glsl-330/shared.vs.bin"},
                    {"byteHash", shared_hash},
                    {"byteSize", 1U}}}}}}},
              {"fragment",
               {{"compiled",
                 {{"glsl-330",
                   {{"runtimePath", "project:/shaders/derived/glsl-330/shared.fs.bin"},
                    {"byteHash", shared_hash},
                    {"byteSize", 1U}}}}}}}}},
            {"uniforms", nlohmann::json::object()},
            {"samplers", nlohmann::json::object()},
        };
    };
    const nlohmann::json shader_materials = {
        {"schema", "noveltea.shader-materials"},
        {"shaders", {{"material-a", shader("A")}, {"material-b", shader("B")}}},
        {"materials",
         {{"a",
           {{"display_name", "A"},
            {"role", "engine-2d"},
            {"shader", "material-a"},
            {"uniforms", nlohmann::json::object()},
            {"textures", nlohmann::json::object()}}},
          {"b",
           {{"display_name", "B"},
            {"role", "engine-2d"},
            {"shader", "material-b"},
            {"uniforms", nlohmann::json::object()},
            {"textures", nlohmann::json::object()}}}}},
    };
    const nlohmann::json options = {
        {"projectName", "Shared Shader Export"},
        {"projectVersion", "1.0"},
        {"display",
         {{"reference_resolution", {{"width", 1920}, {"height", 1080}}},
          {"world_raster_policy", "capped"},
          {"bar_color", "#000000"}}},
        {"accessibility",
         {{"ui_scale", {{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}}},
          {"text_scale", {{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}}}}},
        {"shaderAssetRoot", shader_root.string()},
        {"shaderVariants", nlohmann::json::array({"glsl-330"})},
        {"shaderMaterialMetadata", shader_materials},
        {"requiredShaderBinaryPaths",
         nlohmann::json::array(
             {"shaders/derived/glsl-330/shared.vs.bin", "shaders/derived/glsl-330/shared.fs.bin"})},
        {"fileEntries", nlohmann::json::array(
                            {{{"source", (project_root.root() / "scripts/bootstrap.lua").string()},
                              {"packagePath", "scripts/bootstrap.lua"},
                              {"storage", "auto"}}})},
    };
    const nlohmann::json request = {
        {"project", load_minimal_compiled_project()},
        {"outputPath", (project_root.root() / "shared-shaders.ntpkg").string()},
        {"options", options},
    };

    const auto result = noveltea::tooling::export_package(request.dump());
    INFO(result.response_json);
    REQUIRE(result.exit_code == 0);
    const auto response = nlohmann::json::parse(result.response_json, nullptr, false);
    REQUIRE_FALSE(response.is_discarded());
    CHECK(response.value("ok", false));
    CHECK(response.value("success", false));
}

TEST_CASE("package export certifies prepared video through the normal media inventory")
{
    ProjectRootFixture root;
    auto project = load_minimal_compiled_project();
    project["resources"]["assets"].push_back({{"id", "video"},
                                              {"kind", "video"},
                                              {"path", "assets/video/source.mov"},
                                              {"aliases", nlohmann::json::array()}});
    project["resources"]["animations"] = nlohmann::json::array(
        {{{"id", "video-animation"},
          {"canvas", {{"width", 96}, {"height", 64}}},
          {"defaultMotionId", "idle"},
          {"motions", nlohmann::json::array({{{"id", "idle"},
                                              {"kind", "video"},
                                              {"video", {{"kind", "asset"}, {"id", "video"}}},
                                              {"markers", nlohmann::json::array()}}})}}});
    const std::string browser = "assets/.prepared-media/video/opaque.webm";
    const nlohmann::json media = {
        {"schema", "noveltea.private.prepared-media"},
        {"version", 1},
        {"motions", nlohmann::json::array(
                        {{{"animationId", "video-animation"},
                          {"motionId", "idle"},
                          {"representation", "opaque-vp9-webm"},
                          {"contentHash", std::string(64, 'a')},
                          {"frames", nlohmann::json::array({{{"durationMs", 1000}}})},
                          {"browserVideo", {{"path", browser}, {"width", 96}, {"height", 64}}}}})}};
    auto files = nlohmann::json::array();
    for (const auto& path :
         {std::string{"scripts/bootstrap.lua"}, std::string{"assets/video/source.mov"}, browser})
        files.push_back({{"source", (root.root() / "scripts/bootstrap.lua").string()},
                         {"packagePath", path},
                         {"storage", "auto"}});
    nlohmann::json request = {
        {"project", project},
        {"outputPath", (root.root() / "video.ntpkg").string()},
        {"options",
         {{"projectName", "Video Export"},
          {"projectVersion", "1.0"},
          {"display",
           {{"reference_resolution", {{"width", 1920}, {"height", 1080}}},
            {"world_raster_policy", "capped"},
            {"bar_color", "#000000"}}},
          {"accessibility",
           {{"ui_scale", {{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}}},
            {"text_scale", {{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}}}}},
          {"fileEntries", files},
          {"textEntries",
           nlohmann::json::array({{{"packagePath", "assets/.prepared-media/manifest.json"},
                                   {"text", media.dump()},
                                   {"storage", "compressed"}}})}}}};
    auto result = noveltea::tooling::export_package(request.dump());
    INFO(result.response_json);
    CHECK(result.exit_code == 0);
    request["options"]["fileEntries"].erase(2);
    result = noveltea::tooling::export_package(request.dump());
    CHECK(result.exit_code != 0);
    CHECK(result.response_json.find("export.missing_prepared_media") != std::string::npos);
}

TEST_CASE("native UI playback marks compiled-project admission failures for cache recovery")
{
    ScopedEnvironmentVariable worker("NOVELTEA_ENGINE_WORKER", engine_worker_for_test());
    const nlohmann::json request = {
        {"project", nlohmann::json{{"schema", "noveltea.compiled.project"}}},
        {"spec",
         {{"schema", "noveltea.editor.playback"},
          {"version", 1},
          {"id", "invalid-ui-project"},
          {"steps", nlohmann::json::array()},
          {"finalExpectations", nlohmann::json::array()}}},
    };

    const auto result = noveltea::tooling::run_ui_test(request.dump());
    const auto response = nlohmann::json::parse(result.response_json, nullptr, false);
    REQUIRE_FALSE(response.is_discarded());
    CHECK(response.value("ok", true) == false);
    CHECK(response.value("compiledProjectAdmissionRejected", false) == true);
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
    auto project = nlohmann::json::parse(stream);
    for (auto& system_layout : project["settings"]["systemLayouts"]) {
        if (system_layout.value("role", std::string{}) == "game-hud")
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
    auto layout = std::find_if(layouts.begin(), layouts.end(), [](const auto& candidate) {
        return candidate.value("id", std::string{}) == "stateful-overlay";
    });
    REQUIRE(layout != layouts.end());
    (*layout)["rml"] = {{"kind", "asset"}, {"asset", {{"kind", "asset"}, {"id", "text-rml"}}}};
    (*layout)["rcss"] = {{"kind", "asset"}, {"asset", {{"kind", "asset"}, {"id", "text-rcss"}}}};
    (*layout)["lua"] = {{"kind", "inline"}, {"text", layout_lua}};
    (*layout)["script"] = {{"enabled", true}, {"namespace", "layout_test"}};
    (*layout)["dependencies"] = {
        {"fonts", nlohmann::json::array()},
        {"images", nlohmann::json::array()},
        {"materials", nlohmann::json::array()},
        {"scripts", nlohmann::json::array({"project:/scripts/layout.lua"})},
        {"stylesheets", nlohmann::json::array({{{"kind", "asset"}, {"id", "text-rcss"}}})},
        {"data", nlohmann::json::array()},
    };

    // Keep the fixture's unrelated title Layout inert so this test isolates the file-backed
    // gameplay Layout while leaving the project-file Script Module available for runtime
    // certification through the same project-root mount.
    for (auto& candidate : layouts) {
        if (candidate.value("id", std::string{}) != "hud-assets")
            continue;
        candidate["dependencies"] = {
            {"fonts", nlohmann::json::array()},       {"images", nlohmann::json::array()},
            {"materials", nlohmann::json::array()},   {"scripts", nlohmann::json::array()},
            {"stylesheets", nlohmann::json::array()}, {"data", nlohmann::json::array()}};
        candidate["rml"] = {{"kind", "inline"}, {"text", "<div></div>"}};
        candidate["rcss"] = {{"kind", "inline"}, {"text", ""}};
        candidate["lua"] = {{"kind", "inline"}, {"text", ""}};
        candidate["script"]["enabled"] = false;
    }

    const auto shader_materials = nlohmann::json::parse(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "sprite-shader":{"display_name":"Sprite",
          "interface_contract":"noveltea.material-preset:engine-2d:1",
          "interface_fingerprint":"sha256:49111ad3e9c928953f510a57100419f761118d42f65bafe1786d56a858ae74b9",
          "roles":["engine-2d"],"role_bindings":{},
          "stages":{"vertex":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.vs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}},
                    "fragment":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.fs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}}},
          "uniforms":{},"samplers":{"s_texColor":{"type":"texture2d","stage":0,"binding":null}}},
        "layout-shader":{"display_name":"Layout",
          "interface_contract":"noveltea.material-preset:rmlui-decorator:1",
          "interface_fingerprint":"sha256:13861c8862bc8406cc2a3575a6a81e504c8f85943b9fcb5f9b4de8bf075245f8",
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
    })json");
    const nlohmann::json request = {
        {"project", std::move(project)},
        {"projectRoot", project_root.generic_string()},
        {"shaderMaterialMetadata", shader_materials},
        {"spec",
         {{"schema", "noveltea.editor.playback"},
          {"version", 1},
          {"id", "ui-layout-signal"},
          {"steps",
           nlohmann::json::array(
               {{{"index", 0},
                 {"input",
                  {{"type", "ui-click"},
                   {"documentId", "layout:stateful-overlay"},
                   {"selector", "#confirm"}}},
                 {"expectations", nlohmann::json::array({{{"id", "signal-mutated-count"},
                                                          {"type", "property"},
                                                          {"operator", "eq"},
                                                          {"scope", "global"},
                                                          {"ownerId", ""},
                                                          {"propertyId", "count"},
                                                          {"value", 7}},
                                                         {{"id", "confirm-present"},
                                                          {"type", "ui-element"},
                                                          {"operator", "present"},
                                                          {"documentId", "layout:stateful-overlay"},
                                                          {"selector", "#confirm"},
                                                          {"field", "present"},
                                                          {"value", true}},
                                                         {{"id", "confirm-visible"},
                                                          {"type", "ui-element"},
                                                          {"operator", "eq"},
                                                          {"documentId", "layout:stateful-overlay"},
                                                          {"selector", "#confirm"},
                                                          {"field", "visible"},
                                                          {"value", true}}})}},
                {{"index", 1},
                 {"input", {{"type", "continue"}}},
                 {"expectations", nlohmann::json::array()}}})},
          {"finalExpectations", nlohmann::json::array()}}},
    };

    const auto result = noveltea::tooling::run_ui_test(request.dump());
    INFO(result.response_json);
    REQUIRE(result.exit_code == 0);
    const auto response = nlohmann::json::parse(result.response_json, nullptr, false);
    REQUIRE_FALSE(response.is_discarded());
    INFO(response.dump(2));
    REQUIRE(response.value("ok", false));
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
