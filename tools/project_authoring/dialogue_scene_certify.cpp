#include "room_session.hpp"
#include "dialogue_scene_semantics.hpp"

#include <jsoncons/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
using namespace noveltea::authoring;
using Json = jsoncons::ojson;

void require(bool ok, std::string_view message)
{
    if (!ok)
        throw std::runtime_error(std::string(message));
}

std::string read(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    require(static_cast<bool>(stream), "Cannot read Project fixture");
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void write(const std::filesystem::path& path, std::string_view contents)
{
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    require(static_cast<bool>(stream), "Cannot write Project fixture");
}

struct Fixture {
    std::filesystem::path path;
    explicit Fixture(const std::filesystem::path& source)
    {
        path = std::filesystem::temp_directory_path() /
               ("noveltea-dialogue-scene-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::copy(source, path, std::filesystem::copy_options::recursive);
    }
    ~Fixture()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

bool has(const std::vector<Diagnostic>& values, std::string_view path, std::string_view code)
{
    for (const auto& value : values)
        if (value.path == path && (code.empty() || value.code == code))
            return true;
    return false;
}

void certify_interrupts()
{
    const auto source = Json::parse(R"json({"id":"trial","data":{"entryBlockId":"start",
      "interrupts":[{"id":"press","payload":[],"sources":[],"routes":[
        {"id":"press-any","canReturn":true,"effects":[],"target":{"kind":"block","blockId":"aside"}}]}],
      "blocks":[
        {"id":"start","type":"sequence","statementNavigation":{"wrap":true},"segments":[
          {"id":"one","type":"line","showOnce":false,"effects":[]}]},
        {"id":"aside","type":"sequence","segments":[
          {"id":"back","type":"return-from-interrupt","position":"next-line"}]}],
      "edges":[]}})json");
    const auto validate = [](const Json& record) {
        return validate_dialogue_scene_local("dialogues", record.to_string());
    };
    const auto clean = validate(source);
    require(clean.accepted && clean.diagnostics.empty(), "Valid Line Interrupts must admit");
    const auto rejects = [&](std::string_view path, std::string_view code, auto&& edit) {
        auto record = source;
        edit(record["data"]);
        require(has(validate(record).diagnostics, path, code),
                "Line Interrupt diagnostic is missing: " + std::string(code));
    };
    rejects("/data/blocks/1/segments/0", "dialogue.interrupt.return-unreachable",
            [](Json& data) { data["interrupts"][0]["routes"][0]["canReturn"] = false; });
    rejects("/data/interrupts/0/routes/0/target", "dialogue.interrupt.target-missing",
            [](Json& data) { data["interrupts"][0]["routes"][0]["target"]["blockId"] = "gone"; });
    rejects("/data/blocks/0/segments/0/effects/0/subject/fieldId",
            "dialogue.interrupt.payload-out-of-scope", [](Json& data) {
                data["blocks"][0]["segments"][0]["effects"] = Json::parse(
                    R"([{"id":"a","kind":"set-visible","visible":true,
                         "subject":{"kind":"interrupt-payload","fieldId":"item"}}])");
            });
    rejects("/data/blocks/0/segments/0/showOnce", "dialogue.navigation.show-once",
            [](Json& data) { data["blocks"][0]["segments"][0]["showOnce"] = true; });
}

void certify_cue_placements()
{
    // Records arrive here normalized, so positions carry their defaults.
    struct Case {
        std::string_view text;
        std::string_view cues;
        std::string_view path; // Relative to the Line; empty means the Line admits.
        std::string_view code;
    };
    const auto camera = R"("kind":"camera","emphasis":{"kind":"flash"})";
    const auto cue = [&](std::string_view id, std::string_view position, std::string_view body) {
        return R"({"id":")" + std::string(id) + R"(",)" + std::string(body) + R"(,"position":)" +
               std::string(position) + "}";
    };
    const auto list = [](std::initializer_list<std::string> cues) {
        std::string result = "[";
        for (const auto& value : cues)
            result += (result.size() > 1 ? "," : "") + value;
        return result + "]";
    };
    const std::string_view voice = R"("kind":"voice")";
    const std::string_view expression = R"("kind":"speaker-expression","expressionId":"smile")";
    const auto first = "/cues/0/position";
    const auto second = "/cues/1/position";
    const auto two_points = list({cue("a", R"({"start":0,"order":0})", camera),
                                  cue("b", R"({"start":0,"order":0})", camera)});
    const auto voices = list({cue("a", R"({"start":0,"order":0,"end":2})", voice),
                              cue("b", R"({"start":1,"order":0,"end":3})", voice)});
    const auto faces = list({cue("a", R"({"start":0,"order":0,"end":2})", expression),
                             cue("b", R"({"start":1,"order":0,"end":3})", expression)});
    const auto adjacent = list({cue("a", R"({"start":0,"order":0,"end":2})", voice),
                                cue("b", R"({"start":2,"order":0,"end":4})", voice)});
    const auto at_end = list({cue("a", R"({"start":4,"order":0})", camera)});
    const auto past_end = list({cue("a", R"({"start":5,"order":0})", camera)});
    const auto reversed = list({cue("a", R"({"start":2,"order":0,"end":2})", voice)});
    const auto fade = std::string(expression) + R"(,"fadeInMs":120,"easing":"ease-out")";
    const auto faded_span = list({cue("a", R"({"start":0,"order":0,"end":2})", fade)});
    const auto faded_point = list({cue("a", R"({"start":0,"order":0})", fade)});
    const auto camera_span = list({cue("a", R"({"start":0,"order":0,"end":2})", camera)});
    for (const auto& item : std::vector<Case>{
             {"Text", at_end, "", ""},
             {"Text", past_end, first, "dialogue.cue.out-of-range"},
             {"[b]e\u0301[/b][icon=key]xy", at_end, "", ""},
             {"[b]e\u0301[/b][icon=key]xy", past_end, first, "dialogue.cue.out-of-range"},
             {"Hi [nt-cue id=pose]", "[]", "/text", "dialogue.line.markup-invalid"},
             {"Text", adjacent, "", ""},
             {"Text", two_points, second, "dialogue.cue.position-duplicate"},
             {"Text", voices, second, "dialogue.cue.span-overlap"},
             {"Text", faces, second, "dialogue.cue.span-overlap"},
             {"Text", faded_span, "", ""},
             {"Text", faded_point, "/cues/0", "dialogue.cue.fade-unsupported"},
             {"Text", reversed, first, "dialogue.cue.span-invalid"},
             {"Text", camera_span, first, "dialogue.cue.span-unsupported"}}) {
        const auto record = R"({"id":"cues","data":{"entryBlockId":"start","edges":[],"blocks":[
          {"id":"start","type":"sequence","segments":[{"id":"line","type":"line",
           "text":{"source":{"kind":"inline","text":")" +
                            std::string(item.text) + R"("},"markup":"active-text"},"cues":)" +
                            std::string(item.cues) + "}]}]}}";
        const auto result = validate_dialogue_scene_local("dialogues", record);
        if (item.code.empty())
            require(result.accepted && result.diagnostics.empty(),
                    "Valid Dialogue Cue placement must admit: " + std::string(item.text) +
                        (result.diagnostics.empty() ? "" : " " + result.diagnostics.front().code));
        else
            require(has(result.diagnostics, "/data/blocks/0/segments/0" + std::string(item.path),
                        item.code),
                    "Dialogue Cue diagnostic is missing: " + std::string(item.code));
    }
    for (const std::string_view position :
         {R"({"offset":0,"order":0})", R"({"start":0,"offset":0})"}) {
        const auto record =
            R"({"id":"cues","label":"Cues","data":{"entryBlockId":"start","blocks":[
          {"id":"start","type":"sequence","segments":[{"id":"line","type":"line","text":"Text",
           "cues":[)" +
            cue("a", position, camera) + R"(]}]}],"completion":{"kind":"end"}}})";
        require(!validate_record("DialoguesRecord", record).accepted,
                "Retired and mixed Dialogue Cue positions must be rejected");
    }
}

void certify(const std::filesystem::path& original)
{
    certify_interrupts();
    certify_cue_placements();
    Fixture fixture(original);
    std::string error;
    const auto witness_path = fixture.path / "records/scenes/sparse-default-witness.yaml";
    write(witness_path, "id: sparse-default-witness\n"
                        "label: Witness\n"
                        "data:\n"
                        "  stage: {kind: inherited}\n"
                        "  events:\n"
                        "    - id: first\n"
                        "      label: first # explicit display label\n"
                        "      type: run-lua\n"
                        "      source: return\n"
                        "  terminal: {kind: return, outcome: null}\n");
    auto witness =
        RoomSession::open_record(fixture.path, "scenes", "sparse-default-witness", error);
    require(witness && witness->snapshot().valid, "Sparse Scene witness must open: " + error);
    const auto new_event =
        Json::parse(witness->snapshot().normalized_json).at("data").at("events").at(0);
    auto added_event = new_event;
    added_event["id"] = "second";
    added_event["label"] = "second";
    const auto added =
        witness->patch(witness->snapshot().working_revision,
                       {{RoomPatch::Operation::Add, "/data/events/1", added_event.to_string()}});
    require(added.accepted && added.snapshot.valid, "New Scene Event must admit: " + added.error);
    const auto physical_events = Json::parse(added.snapshot.source_json).at("data").at("events");
    require(physical_events.at(0).contains("label") && !physical_events.at(1).contains("label") &&
                !physical_events.at(1).contains("timeline"),
            "Native insertion compacts new fields without removing existing explicit defaults");
    const auto saved_witness = witness->save(added.snapshot.disk_source_revision);
    require(saved_witness.accepted &&
                read(witness_path).find("# explicit display label") != std::string::npos,
            "Saving sparse Scene insertion must preserve authored comments: " +
                saved_witness.error);
    std::filesystem::remove(witness_path);
    auto material_scene =
        RoomSession::open_record(fixture.path, "scenes", "materials-engine2d", error);
    require(material_scene && material_scene->snapshot().valid,
            "Feature Lab Scene Material occurrence must normalize");
    const auto material_events =
        Json::parse(material_scene->snapshot().normalized_json).at("data").at("events");
    bool material_checked = false;
    for (std::size_t i = 0; i < material_events.size(); ++i) {
        if (material_events.at(i).at("type") != "material-parameter")
            continue;
        const auto path = "/data/events/" + std::to_string(i) + "/value";
        const auto invalid = material_scene->patch(material_scene->snapshot().working_revision,
                                                   {{RoomPatch::Operation::Replace, path, "null"}});
        require(invalid.accepted && !invalid.snapshot.valid &&
                    has(invalid.snapshot.diagnostics, path, "semantic.scene.material-value"),
                "Scene Material occurrence rejects null with its generated operation code");
        material_checked = true;
        break;
    }
    require(material_checked, "Feature Lab needs a Scene Material occurrence");
    auto command_scene =
        RoomSession::open_record(fixture.path, "scenes", "director-flow-child", error);
    require(command_scene && command_scene->snapshot().valid,
            "Feature Lab Scene Command source must normalize");
    auto commands_record = Json::parse(command_scene->snapshot().normalized_json);
    bool tested_batch = false;
    auto& commands_events = commands_record.at("data").at("events");
    for (std::size_t i = 0; i < commands_events.size(); ++i) {
        if (commands_events.at(i).at("type") != "gameplay-effect-batch")
            continue;
        commands_events.at(i).at("operations").at(0) =
            Json::parse(R"({"id":"illegal-script","kind":"run-lua","source":"return true"})");
        const auto invalid = validate_dialogue_scene_local("scenes", commands_record.to_string());
        require(!invalid.accepted && has(invalid.diagnostics,
                                         "/data/events/" + std::to_string(i) + "/operations/0/kind",
                                         "scene.command.forbidden"),
                "Scene effect batches cannot execute Run Lua Gameplay Commands");
        tested_batch = true;
        break;
    }
    require(tested_batch, "Feature Lab needs a Scene effect batch");
    auto wait_scene = RoomSession::open_record(fixture.path, "scenes", "director-waits", error);
    require(wait_scene && wait_scene->snapshot().valid,
            "Feature Lab Scene wait variants must normalize");
    const auto wait_events =
        Json::parse(wait_scene->snapshot().normalized_json).at("data").at("events");
    bool tested_wait = false;
    for (std::size_t i = 0; i < wait_events.size(); ++i) {
        if (wait_events.at(i).at("type") != "wait")
            continue;
        const auto path = "/data/events/" + std::to_string(i) + "/waitKind";
        const auto invalid =
            wait_scene->patch(wait_scene->snapshot().working_revision,
                              {{RoomPatch::Operation::Replace, path, "\"invalid-wait-kind\""}});
        require(invalid.accepted && !invalid.snapshot.valid &&
                    has(invalid.snapshot.diagnostics, path, "schema.discriminator"),
                "Nested Scene wait discriminator errors must report the exact logical field");
        tested_wait = true;
        break;
    }
    require(tested_wait, "Feature Lab needs a tagged Scene wait variant");
    auto fresh_audio_scene =
        RoomSession::open_record(fixture.path, "scenes", "director-waits", error);
    require(fresh_audio_scene && fresh_audio_scene->snapshot().valid,
            "Audio cue source must normalize");
    auto audio_scene = Json::parse(fresh_audio_scene->snapshot().normalized_json);
    auto& audio_events = audio_scene.at("data").at("events");
    bool tested_audio = false;
    for (std::size_t i = 0; i < audio_events.size(); ++i) {
        auto& event = audio_events.at(i);
        if (event.at("type") != "audio-cue")
            continue;
        event["startMs"] = 125;
        require(validate_record("ScenesRecord", audio_scene.to_string()).accepted,
                "Native Scene schema accepts a one-shot initial offset");
        event["loopRange"] = "full";
        require(!validate_record("ScenesRecord", audio_scene.to_string()).accepted,
                "Native Scene schema rejects a one-shot loop range");
        event["lifetime"] = "desired-loop";
        event["purpose"] = "music";
        event["instanceId"] = "theme";
        event["skipBehavior"] = "stop";
        event["waitForCompletion"] = false;
        event["loopRange"] = Json::parse(R"({"startMs":500,"endMs":1500})");
        require(validate_record("ScenesRecord", audio_scene.to_string()).accepted,
                "Native Scene schema accepts a custom desired loop range");
        event["loopRange"]["endMs"] = 500;
        require(!validate_record("ScenesRecord", audio_scene.to_string()).accepted,
                "Native Scene schema rejects an empty desired loop range");
        tested_audio = true;
        break;
    }
    require(tested_audio, "Feature Lab needs an Audio Cue");

    auto project = ProjectSession::open(fixture.path, error);
    require(project != nullptr, error);
    for (const auto& record : {"dialogues/conversation-paths", "scenes/director-input-child",
                               "scenes/director-flow-child", "scenes/layout-counter"}) {
        const auto inspected = project->inspect_record(record);
        if (!inspected.snapshot.valid)
            for (const auto& diagnostic : inspected.snapshot.diagnostics)
                std::cerr << record << " " << diagnostic.path << " " << diagnostic.code << " "
                          << diagnostic.message << '\n';
        require(inspected.accepted && inspected.snapshot.valid,
                "Feature Lab authored Dialogue/Scene failed admission: " + std::string(record) +
                    ": " + inspected.error);
    }
    const auto baseline = project->snapshot();
    require(baseline.valid, "Native Dialogue/Scene Project snapshot must be valid");

    const auto dialogue = fixture.path / "records/dialogues/conversation-paths.yaml";
    const auto scene = fixture.path / "records/scenes/director-input-child.yaml";
    const auto prior_dialogue = read(dialogue);
    const auto prior_scene = read(scene);
    const auto update = [&](const std::string& path, std::string_view value) {
        const auto changed =
            project->patch(project->snapshot().working_revision,
                           {{RoomPatch::Operation::Replace, path, std::string(value)}});
        require(changed.accepted, "Failed patch " + path + ": " + changed.error);
        return changed;
    };
    const auto invalid_at = [&](const RoomSessionResult& edited, std::string_view path,
                                std::string_view code) {
        if (!has(edited.snapshot.diagnostics, path, code))
            for (const auto& diagnostic : edited.snapshot.diagnostics)
                std::cerr << diagnostic.path << " " << diagnostic.code << ' ' << diagnostic.message
                          << '\n';
        require(!edited.snapshot.valid && has(edited.snapshot.diagnostics, path, code),
                "Expected precise native Flow diagnostic");
    };
    const auto changed =
        update("/dialogues/conversation-paths/data/entryBlockId", "\"missing-block\"");
    require(!changed.snapshot.valid && has(changed.snapshot.diagnostics,
                                           "/dialogues/conversation-paths/data/entryBlockId", ""),
            "Dialogue entry-block corruption must be diagnosed with its logical owner");
    require(!project
                 ->save_owners(changed.snapshot.working_revision, {"dialogues/conversation-paths"},
                               false, TransactionDecision::UseEditDecisions)
                 .accepted,
            "Invalid Dialogue may not be persisted");
    const auto original_record =
        RoomSession::open_record(fixture.path, "dialogues", "conversation-paths", error);
    require(original_record != nullptr, error);
    const auto entry = Json::parse(original_record->snapshot().baseline_json)
                           .at("data")
                           .at("entryBlockId")
                           .as<std::string>();
    const auto repaired =
        update("/dialogues/conversation-paths/data/entryBlockId", Json(entry).to_string());
    require(repaired.snapshot.valid, "Restored Dialogue must be valid");

    const auto edge = Json::parse(original_record->snapshot().normalized_json)
                          .at("data")
                          .at("edges")
                          .at(0)
                          .at("toBlockId")
                          .to_string();
    auto malformed =
        update("/dialogues/conversation-paths/data/edges/0/toBlockId", "\"no-such-target\"");
    invalid_at(malformed, "/dialogues/conversation-paths/data/edges/0/toBlockId",
               "dialogue.edge.target-missing");
    require(update("/dialogues/conversation-paths/data/edges/0/toBlockId", edge).snapshot.valid,
            "Restoring Dialogue graph edge removes diagnostic");

    malformed =
        update("/scenes/director-input-child/data/terminal/outcome", "\"undeclared-outcome\"");
    invalid_at(malformed, "/scenes/director-input-child/data/terminal/outcome",
               "scene.outcome.missing");
    require(update("/scenes/director-input-child/data/terminal/outcome", "\"done\"").snapshot.valid,
            "Scene terminal must reference a declared Outcome");

    malformed =
        update("/scenes/director-flow-child/data/events/0/inputs/0/value", "\"not-a-boolean\"");
    invalid_at(malformed, "/scenes/director-flow-child/data/events/0/inputs/0/value",
               "scene.input.type-mismatch");
    require(!project
                 ->save_owners(malformed.snapshot.working_revision, {"scenes/director-flow-child"},
                               false, TransactionDecision::UseEditDecisions)
                 .accepted,
            "Invalid cross-record Scene input binding cannot be saved");
    require(
        update("/scenes/director-flow-child/data/events/0/inputs/0/value", "false").snapshot.valid,
        "Restoring typed Scene binding repairs reference diagnostic");

    malformed = update("/scenes/director-input-child/data/inputs/0/id", "\"renamed-input\"");
    invalid_at(malformed, "/scenes/director-flow-child/data/events/0/inputs/0/inputId",
               "scene.input.undeclared");
    require(!project
                 ->save_owners(malformed.snapshot.working_revision, {"scenes/director-input-child"},
                               false, TransactionDecision::UseEditDecisions)
                 .accepted,
            "Scene input declaration edits must respect inspected dependent callers");
    require(update("/scenes/director-input-child/data/inputs/0/id", "\"enabled\"").snapshot.valid,
            "Repaired Scene input declaration restores dependent caller");

    malformed = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Replace, "/scenes/director-flow-child/data/events/0/type",
          "\"start-detached-scene\""},
         {RoomPatch::Operation::Add, "/scenes/director-flow-child/data/events/0/owner",
          "\"runtime-session\""}});
    require(malformed.accepted, malformed.error);
    invalid_at(malformed, "/scenes/director-flow-child/data/events/0/scene",
               "scene.detached.unsafe");
    auto restored_detached = project->patch(
        malformed.snapshot.working_revision,
        {{RoomPatch::Operation::Remove, "/scenes/director-flow-child/data/events/0/owner", ""},
         {RoomPatch::Operation::Replace, "/scenes/director-flow-child/data/events/0/type",
          "\"call-scene\""}});
    require(restored_detached.accepted && restored_detached.snapshot.valid,
            "Restoring the foreground Scene call repairs unsafe detached ownership");

    const auto flow_source =
        RoomSession::open_record(fixture.path, "scenes", "director-flow-child", error);
    require(flow_source && flow_source->snapshot().valid,
            "Feature Lab Scene call graph must remain physically source-owned");
    const auto original_terminal =
        Json::parse(flow_source->snapshot().normalized_json).at("data").at("terminal").to_string();
    malformed = update(
        "/scenes/director-flow-child/data/terminal",
        R"({"kind":"continue-scene","scene":{"$ref":{"collection":"scenes","id":"director-flow-child"}},"inputs":[]})");
    invalid_at(malformed, "/scenes/director-flow-child/data/terminal", "scene.unconditional-cycle");
    require(update("/scenes/director-flow-child/data/terminal", original_terminal).snapshot.valid,
            "Restoring terminal eliminates unconditional Scene cycle");

    const auto initial_entrypoint = Json::parse(baseline.normalized_json).at("entrypoint");
    const auto contextual = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Replace, "/entrypoint/kind", "\"scene\""},
         {RoomPatch::Operation::Replace, "/entrypoint/id", "\"director-input-child\""}});
    require(contextual.accepted, "Native Project entrypoint patch failed");
    invalid_at(contextual, "/scenes/director-input-child/data/terminal",
               "scene.entrypoint.invalid-terminal");
    require(!project
                 ->save_owners(contextual.snapshot.working_revision, {"project"}, false,
                               TransactionDecision::UseEditDecisions)
                 .accepted,
            "Invalid Project-entrypoint Scene may not be saved through manifest ownership");
    const auto restored_entrypoint = project->patch(
        contextual.snapshot.working_revision, {{RoomPatch::Operation::Replace, "/entrypoint/kind",
                                                initial_entrypoint.at("kind").to_string()},
                                               {RoomPatch::Operation::Replace, "/entrypoint/id",
                                                initial_entrypoint.at("id").to_string()}});
    require(restored_entrypoint.accepted && restored_entrypoint.snapshot.valid,
            "Restoring the Project entrypoint removes Scene terminal diagnostics");

    const auto scene_edit =
        update("/scenes/director-input-child/data/inputs/0/label", "\"Renamed input label\"");
    require(scene_edit.snapshot.valid && read(scene) == prior_scene &&
                read(dialogue) == prior_dialogue,
            "Scene edit must remain working-only until Save");
    const auto saved =
        project->save_owners(scene_edit.snapshot.working_revision, {"scenes/director-input-child"},
                             false, TransactionDecision::UseEditDecisions);
    require(saved.accepted && saved.snapshot.valid && read(dialogue) == prior_dialogue &&
                read(scene) != prior_scene,
            "Scene Save must preserve independently owned Dialogue source");
    auto reopened = RoomSession::open_record(fixture.path, "scenes", "director-input-child", error);
    require(reopened && reopened->snapshot().valid &&
                Json::parse(reopened->snapshot().normalized_json)
                        .at("data")
                        .at("inputs")
                        .at(0)
                        .at("label") == "Renamed input label",
            "Scene Save must reopen to the same normalized authored value");
    const auto after = read(scene);
    require(project->save_owners(saved.snapshot.working_revision, {"scenes/director-input-child"},
                                 false, TransactionDecision::UseEditDecisions)
                    .accepted &&
                read(scene) == after,
            "No-op Scene Save must not rewrite source bytes");
}
} // namespace

int main(int argc, char** argv)
{
    try {
        if (argc == 5 && std::string_view(argv[1]) == "--normalized") {
            std::string error;
            auto owner = RoomSession::open_record(argv[2], argv[3], argv[4], error);
            require(owner != nullptr, error);
            const auto normalized = owner->snapshot();
            if (!normalized.valid)
                for (const auto& issue : normalized.diagnostics)
                    std::cerr << issue.path << " " << issue.code << " " << issue.message << '\n';
            require(normalized.valid,
                    "Native normalization failed: " + std::string(argv[3]) + "/" + argv[4]);
            std::cout << normalized.normalized_json << '\n';
            return 0;
        }
        require(argc == 2, "Expected Feature Lab root or normalized record request");
        certify(argv[1]);
        std::cout << "Native Dialogue/Scene Project certification passed.\n";
    } catch (const std::exception& e) {
        std::cerr << "Native Dialogue/Scene certification failed: " << e.what() << '\n';
        return 1;
    }
}
