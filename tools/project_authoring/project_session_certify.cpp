#include "room_session.hpp"
#include "validation_work_instrumentation.hpp"
#include "source_authority.hpp"

#include <jsoncons/json.hpp>
#include <jsoncons_ext/jsonpointer/jsonpointer.hpp>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <algorithm>
#include <array>
#include <noveltea/core/fingerprint.hpp>
#include <set>
#include <tuple>

#ifdef __linux__
#include <fcntl.h>
#include <unistd.h>
#endif

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace {
using namespace noveltea::authoring;
using Json = jsoncons::ojson;

void require(bool condition, std::string_view message)
{
    if (!condition)
        throw std::runtime_error(std::string(message));
}

std::string read(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    require(static_cast<bool>(in), "Cannot read certification source");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write(const std::filesystem::path& path, std::string_view source)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << source;
    require(static_cast<bool>(out), "Cannot write certification source");
}

struct TemporaryProject {
    std::filesystem::path root;
    explicit TemporaryProject(const std::filesystem::path& fixture)
    {
        const auto source = std::filesystem::canonical(fixture);
        require(std::filesystem::is_regular_file(source / "project.yaml"),
                "Missing certification Project manifest: " + source.string());
        std::random_device random;
        for (int attempt = 0; attempt < 64; ++attempt) {
            auto candidate =
                std::filesystem::temp_directory_path() /
                ("noveltea-project-session-" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                 std::to_string(random()));
            if (std::filesystem::create_directory(candidate)) {
                root = std::move(candidate);
                break;
            }
        }
        require(!root.empty(), "Cannot reserve independent certification Project directory");
        try {
            // Never traverse generated state in the shared fixture: another
            // CTest may create or remove its local cache during this copy.
            for (const auto& entry : std::filesystem::directory_iterator(source)) {
                if (entry.path().filename() == ".noveltea")
                    continue;
                std::filesystem::copy(entry.path(), root / entry.path().filename(),
                                      std::filesystem::copy_options::recursive);
            }
        } catch (...) {
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
            throw;
        }
    }
    ~TemporaryProject()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
};

void working_generation_roundtrip(const std::filesystem::path& fixture, bool feature_lab = false)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto project = ProjectSession::open_editor(temp.root, error);
    require(project != nullptr, "Working generation Project opens: " + error);
    project->enable_editor_source_observation();

    const auto empty_projection = [] {
        Json state = Json::object();
        for (const auto* domain : {"project", "sourceRevisions", "overlays", "deletions"})
            state[domain] = Json::object();
        return state;
    };
    auto state = empty_projection();
    const auto capture = [&](std::optional<std::string_view> base) {
        ValidationWorkCounters work;
        ProjectSession::WorkingValidationGeneration offer;
        {
            ScopedValidationWork measured(work);
            offer = project->working_validation_generation(project->working_revision(), base);
        }
        require(work.get<WorkCounter::CompleteProjectPreparations>() == 0 &&
                    work.get<WorkCounter::CompleteProjectBytesSerialized>() == 0,
                "Native generation capture must not prepare or serialize a complete Project");
        auto metadata = Json::parse(offer.metadata);
        auto changes = Json::parse(offer.payload);
        metadata["replacements"] = std::move(changes["replacements"]);
        metadata["removals"] = std::move(changes["removals"]);
        return metadata;
    };
    const auto apply = [&](const Json& delta) {
        require(delta.at("status") == "ok", "Expected admitted generation: " + delta.to_string());
        if (delta.at("baseProjectionId").is_null())
            state = empty_projection();
        const auto& removed = delta.at("removals");
        for (std::size_t i = removed.size(); i > 0; --i)
            jsoncons::jsonpointer::remove(
                state, jsoncons::jsonpointer::json_pointer(removed.at(i - 1).as<std::string>()));
        for (const auto& change : delta.at("replacements").object_range())
            jsoncons::jsonpointer::add(
                state, jsoncons::jsonpointer::json_pointer(std::string(change.key())),
                change.value());
        return delta.at("projectionId").as<std::string>();
    };
    const auto oracle = [&] {
        // Compare actual reconstructed compiler inputs and physical evidence,
        // not merely the number of keys in a synthetic diff.
        const auto complete = project->prepare_complete_working(project->working_revision());
        require(complete.accepted, "Complete oracle is valid: " + complete.error);
        require(jsoncons::json::parse(complete.complete_project_json) ==
                    jsoncons::json::parse(state.at("project").to_string()),
                "Reconstructed native generation differs from complete preparation");
        const auto& revisions = state.at("sourceRevisions");
        for (const auto& [path, _] : complete.source_revisions)
            require(revisions.contains(path), "Missing native generation source proof: " + path);
        for (const auto& entry : revisions.object_range()) {
            const std::string path(entry.key());
            const auto revision = entry.value().as<std::string>();
            const auto& overlays = state.at("overlays");
            if (overlays.contains(path))
                require(source_revision_matches(overlays.at(path).as<std::string>(), revision),
                        "Native overlay proof differs from emitted bytes: " + path);
            else if (revision == "absent")
                require(state.at("deletions").contains(path) ||
                            !std::filesystem::exists(temp.root / path),
                        "Unexpected absent native source: " + path);
            else
                require(source_revision_matches(read(temp.root / path), revision),
                        "Native disk proof differs from exact source bytes: " + path);
        }
    };
    const auto patch = [&](std::vector<RoomPatch> patches) {
        const auto changed = project->patch(project->working_revision(), patches);
        require(changed.accepted, "Working generation mutation accepted: " + changed.error);
    };
    const auto initial = capture(std::nullopt);
    auto base = apply(initial);
    oracle();
    const auto warm = capture(base);
    require(warm.at("replacements").empty() && warm.at("removals").empty() &&
                warm.at("projectionId") == base,
            "Unchanged generation emits no fragments");

    if (feature_lab) {
        patch({{RoomPatch::Operation::Replace,
                "/dialogues/interview-hidden/data/blocks/0/segments/0/text",
                R"("A revised [b]letter[/b].")"}});
        const auto changed = capture(base);
        require(changed.at("replacements").contains("/project/dialogues/interview-hidden"),
                "Feature Lab Dialogue edit emits a native record replacement");
        for (const auto& entry : changed.at("replacements").object_range())
            require(!entry.key().starts_with("/project/dialogues/") ||
                        entry.key() == "/project/dialogues/interview-hidden",
                    "Unrelated Feature Lab Dialogues must not be transferred");
        base = apply(changed);
        oracle();
        std::cout << "Feature Lab native generation JSON bytes: full=" << initial.to_string().size()
                  << ", warm=" << warm.to_string().size()
                  << ", Dialogue edit=" << changed.to_string().size() << '\n';
        return;
    }

    patch({{RoomPatch::Operation::Replace, "/rooms/unrelated/label", R"("First edit")"}});
    const auto missed = capture(base);
    require(missed.at("replacements").contains("/project/rooms/unrelated"),
            "One dirty Room produces its native record fragment");
    require(!missed.at("replacements").contains("/project/rooms/start"),
            "Unrelated Room must not be transferred");
    // Deliberately do not acknowledge or apply this offer.
    patch(
        {{RoomPatch::Operation::Replace, "/dialogues/probe-dialogue/data/blocks/0/segments/0/text",
          R"("A revised Dialogue passage.")"}});
    const auto coalesced = capture(base);
    require(coalesced.at("replacements").contains("/project/rooms/unrelated") &&
                coalesced.at("replacements").contains("/project/dialogues/probe-dialogue") &&
                !coalesced.at("replacements").contains("/project/rooms/start"),
            "Coalescing retains every change since the actual acknowledged base");
    base = apply(coalesced);
    oracle();
    require(read(temp.root / "records/rooms/unrelated.yaml").find("First edit") ==
                std::string::npos,
            "Generation transport never saves working YAML");

    patch({{RoomPatch::Operation::Add, "/dialogues/probe-dialogue/data/defaultSpeaker",
            R"("missing-generation-character")"}});
    const auto invalid = capture(base);
    require(invalid.at("status") == "invalid" && invalid.at("projectionId").is_null() &&
                invalid.at("replacements").empty(),
            "Invalid admission cannot supply a new generation");
    patch({{RoomPatch::Operation::Remove, "/dialogues/probe-dialogue/data/defaultSpeaker", ""}});
    base = apply(capture(base));
    oracle();

    auto added = Json::parse(project->record_snapshot("rooms/unrelated")->source_json);
    added["id"] = "generation-added";
    patch({{RoomPatch::Operation::Add, "/rooms/generation-added", added.to_string()}});
    const auto created = capture(base);
    require(created.at("replacements").contains("/project/rooms/generation-added"),
            "Unsaved creation contributes a native record");
    base = apply(created);
    oracle();
    // A rename is one authored transaction containing a record addition
    // and removal. Inverse/forward replay must synchronize against the
    // acknowledged generation rather than an obsolete mutation history.
    auto renamed = added;
    renamed["id"] = "generation-renamed";
    const auto rename = [&] {
        patch({{RoomPatch::Operation::Add, "/rooms/generation-renamed", renamed.to_string()},
               {RoomPatch::Operation::Remove, "/rooms/generation-added", ""}});
        const auto changed = capture(base);
        require(changed.at("replacements").contains("/project/rooms/generation-renamed"),
                "Rename contributes the replacement native record");
        base = apply(changed);
        oracle();
        require(!state.at("project").at("rooms").contains("generation-added"),
                "Rename removes the old record identity");
    };
    rename();
    patch({{RoomPatch::Operation::Add, "/rooms/generation-added", added.to_string()},
           {RoomPatch::Operation::Remove, "/rooms/generation-renamed", ""}});
    base = apply(capture(base));
    oracle();
    require(state.at("project").at("rooms").contains("generation-added") &&
                !state.at("project").at("rooms").contains("generation-renamed"),
            "Inverse rename restores the old acknowledged identity");
    rename();
    patch({{RoomPatch::Operation::Remove, "/rooms/generation-renamed", ""}});
    base = apply(capture(base));
    oracle();
    require(!state.at("project").at("rooms").contains("generation-renamed"),
            "Unsaved deletion removes the corresponding fragment");

    const auto saved = project->save_owners(project->working_revision(),
                                            {"rooms/unrelated", "dialogues/probe-dialogue"}, false,
                                            TransactionDecision::KeepComments);
    require(saved.accepted, "Actual Save succeeds: " + saved.error);
    base = apply(capture(base));
    oracle();
    require(state.at("overlays").empty(), "Save removes working source overlays");

    const auto unknown = capture("lost-generation");
    require(unknown.at("status") == "resync-required", "Unknown acknowledgment fails closed");
    base = apply(capture(std::nullopt));
    oracle();
    require(capture(base).at("replacements").empty(),
            "Exceptional full recovery returns to incremental synchronization");
    std::cout << "Native acknowledged working-generation fragment roundtrip passed.\n";
}

void stage_viewport_edit_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    const auto path = temp.root / "records/stages/viewport-cert.yaml";
    std::filesystem::create_directories(path.parent_path());
    const std::string original = R"(id: viewport-cert
label: Viewport certification
data:
  space: world-3d
  nodes:
    - id: camera
      camera:
        projection: perspective-3d
    - id: box
      transform:
        position: [0, 0, 0]
      mesh:
        primitive: box
)";
    write(path, original);
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Stage viewport fixture opens: " + error);
    require(project->inspect_record("stages/viewport-cert").accepted,
            "Native Project admits Stage record");
    const std::string position = "/stages/viewport-cert/data/nodes/1/transform/position";
    const auto revision = project->working_revision();
    const auto moved =
        project->patch(revision, {{RoomPatch::Operation::Replace, position, "[1,2,3]"}});
    require(moved.accepted && moved.snapshot.working_revision == revision + 1,
            "Stage move accepted as one native revision: " + moved.error);
    require(read(path) == original, "Stage drag release does not write source before Save");
    const auto stale =
        project->patch(revision, {{RoomPatch::Operation::Replace, position, "[9,9,9]"}});
    require(!stale.accepted && project->working_revision() == revision + 1,
            "Stale Stage drag is rejected without advancing revision");
    const auto undone = project->patch(project->working_revision(),
                                       {{RoomPatch::Operation::Replace, position, "[0,0,0]"}});
    require(undone.accepted, "Inverse Stage move accepted: " + undone.error);
    // Compare the fast publication with the independent, complete lazy
    // editor snapshot, including ordering and location of every diagnostic.
    const auto signature = [](const RoomSessionSnapshot& state) {
        std::vector<std::tuple<std::string, std::string, std::string, std::string, std::string,
                               std::optional<std::size_t>, std::optional<std::size_t>>>
            result;
        for (const auto& diagnostic : state.diagnostics)
            result.emplace_back(diagnostic.path, diagnostic.code, diagnostic.message,
                                diagnostic.severity, diagnostic.source_path, diagnostic.line,
                                diagnostic.column);
        return result;
    };
    const auto verify = [&](const RoomSessionResult& result) {
        const auto fresh = project->snapshot();
        require(result.accepted && result.snapshot.working_revision == fresh.working_revision &&
                    result.snapshot.source_json == fresh.source_json &&
                    result.snapshot.normalized_json == fresh.normalized_json &&
                    result.snapshot.baseline_json == fresh.baseline_json &&
                    result.snapshot.dirty == fresh.dirty && result.snapshot.valid == fresh.valid &&
                    signature(result.snapshot) == signature(fresh),
                "Stage Patch publication exactly matches full lazy diagnostic assembly");
    };
    const auto pose = [&](std::string_view value, bool reusable) {
        const bool watched = project->source_watcher_proof_available();
        ValidationWorkCounters work;
        RoomSessionResult result;
        {
            ScopedValidationWork measured(work);
            result =
                project->patch(project->working_revision(),
                               {{RoomPatch::Operation::Replace, position, std::string(value)}});
        }
        verify(result);
        if constexpr (validation_counters_enabled) {
            if (watched && reusable)
                require(work.get<WorkCounter::ProjectPatchDiagnosticReuses>() == 1 &&
                            work.get<WorkCounter::ProjectSnapshotAssemblies>() == 0 &&
                            work.get<WorkCounter::EditorRecordContributionChecks>() == 0 &&
                            work.get<WorkCounter::ProjectPatchOwnerClones>() == 1,
                        "Warm direct Stage transform must not revisit unrelated owners");
            if (!reusable)
                require(work.get<WorkCounter::ProjectPatchDiagnosticReuses>() == 0,
                        "Unproven Stage mutations must use the full diagnostic path");
        }
        return result;
    };
    const auto redone = pose("[1,2,3]", true);
    require(redone.snapshot.dirty, "Redo Stage move is dirty");
    const auto revision_before_noop = project->working_revision();
    const auto noop = project->patch(revision_before_noop,
                                     {{RoomPatch::Operation::Replace, position, "[1,2,3]"}});
    require(noop.accepted && noop.affected_records.empty() &&
                noop.snapshot.working_revision == revision_before_noop,
            "Redundant Stage transform retains revision without losing the publication proof");
    require(!pose("[0,0,0]", true).snapshot.dirty, "Undo last dirty Stage makes Project clean");
    const std::string room = "/rooms/properties-and-traits/label";
    const auto room_edit = project->patch(
        project->working_revision(), {{RoomPatch::Operation::Replace, room, "\"Dirty Room\""}});
    require(room_edit.accepted && room_edit.snapshot.valid, "Unrelated Room can be edited");
    require(pose("[1,2,3]", true).snapshot.dirty, "Dirty Stage and Room remain dirty");
    require(pose("[0,0,0]", true).snapshot.dirty,
            "Undo of Stage must not erase unrelated Room dirty state");
    const auto bad = pose("[\"invalid\",0,0]", false);
    require(!bad.snapshot.valid && !bad.snapshot.diagnostics.empty(),
            "Invalid transform is retained for repair with native diagnostics");
    require(pose("[1,2,3]", false).snapshot.valid,
            "Repair retracts invalid transform diagnostics through full path");
    const auto physical_room = temp.root / "records/rooms/room-lifecycle-roundtrip.yaml";
    write(physical_room, read(physical_room) + "\n# unrelated physical change\n");
    pose("[2,3,4]", false);
    require(project->observe_sources().authoritative, "External edit is observed before Save");
    pose("[1,2,3]", false);
    const auto saved = project->save_owners(project->working_revision(), {"stages/viewport-cert"},
                                            false, TransactionDecision::KeepComments, {});
    require(saved.accepted && read(path) != original, "Stage owner saves: " + saved.error);
    auto reopened = ProjectSession::open(temp.root, error);
    require(reopened && reopened->inspect_record("stages/viewport-cert").accepted,
            "Saved Stage is admitted after reopening: " + error);
    const auto document =
        Json::parse(reopened->record_snapshots().at("stages/viewport-cert").normalized_json);
    require(document.at("data").at("nodes").at(1).at("transform").at("position") ==
                Json::parse("[1,2,3]"),
            "Reopened Stage retains committed transform");
}

void settings_fallback_scoped_save(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Project Settings scoped Save fixture must open");
    const auto room_path = temp.root / "records/rooms/properties-and-traits.yaml";
    const auto project_path = temp.root / "project.yaml";
    const auto room_bytes = read(room_path);
    const auto source = read(project_path);
    const auto room = project->patch(
        project->working_revision(),
        {{RoomPatch::Operation::Replace, "/rooms/properties-and-traits/data/displayName",
          "\"A Room left unsaved\""}});
    require(room.accepted && room.snapshot.dirty, "Room edit is staged but not saved");
    const auto fallback = project->patch(
        project->working_revision(),
        {{RoomPatch::Operation::Replace, "/undefinedInteractionProgram/outcome", "\"handled\""}});
    require(fallback.accepted && fallback.snapshot.dirty,
            "Project Settings fallback edit is staged in native Project");
    const auto paths = project->resolve_save_units({"project:settings"});
    require(paths.contains("project"), "Settings logical unit resolves to Project source");
    const auto saved = project->save_owners(project->working_revision(), {"project"}, false,
                                            TransactionDecision::KeepComments, paths);
    require(saved.accepted,
            "Project Settings scoped Save must accept fallback edit: " + saved.error);
    require(read(project_path) != source,
            "Project Settings scoped Save must modify the project manifest source");
    require(read(project_path).find("outcome: handled") != std::string::npos,
            "Project Settings scoped Save must persist the edited fallback outcome");
    require(read(room_path) == room_bytes,
            "Project Settings scoped Save must leave unsaved Room source unchanged");
    require(project->record_snapshots().at("rooms/properties-and-traits").dirty,
            "Project Settings scoped Save must retain the unsaved Room overlay");
    auto cold = ProjectSession::open(temp.root, error);
    require(cold != nullptr && read(project_path).find("outcome: handled") != std::string::npos,
            "Saved Project settings survive reopening without altering unsaved Room source");
}

void presentation_edit_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Cannot open Room editing performance fixture: " + error);
    const auto room_path = temp.root / "records/rooms/properties-and-traits.yaml";
    const auto original = project->inspect_record("rooms/properties-and-traits");
    require(original.accepted && original.snapshot.valid,
            "Feature Lab Room must be a valid inspected owner");
    const auto id = std::string("rooms/properties-and-traits");
    const auto path = "/rooms/properties-and-traits/data/displayName";
    const auto before = project->record_snapshots().at(id);
    require(before.normalized_json == before.normalized_baseline_json,
            "Clean Room normalized baseline must match its working value");
    require(project->inspect_record("traits").accepted, "Feature Lab Traits must be inspectable");
    ValidationWorkCounters selected_work;
    {
        ScopedValidationWork measurement(selected_work);
        require(project->record_snapshot(id).has_value() &&
                    !project->record_snapshot("rooms/not-inspected").has_value(),
                "Selected record publication returns resident owners only");
    }
    require(selected_work.get<WorkCounter::RecordSnapshotAssemblies>() == 1,
            "Delta publication must not assemble other inspected record snapshots");

    for (int i = 0; i < 3; ++i) {
        const auto saved_before_edit = read(room_path);
        const auto value = "Presentation edit " + std::to_string(i);
        ValidationWorkCounters patch_work;
        RoomSessionResult updated;
        {
            ScopedValidationWork measurement(patch_work);
            updated =
                project->patch(project->working_revision(),
                               {{RoomPatch::Operation::Replace, path, Json(value).to_string()}});
        }
        require(updated.accepted && updated.snapshot.valid && updated.snapshot.dirty &&
                    updated.affected_records == std::vector<std::string>{id} &&
                    read(room_path) == saved_before_edit,
                "A Room display-name edit only changes the unsaved Room working state");
        require(patch_work.get<WorkCounter::ProjectSnapshotAssemblies>() == 2,
                "Accepted patch needs exactly the before and new working revision snapshots");
        require(patch_work.get<WorkCounter::EditorUnopenedTestChecks>() == 0 &&
                    patch_work.get<WorkCounter::EditorUnopenedInteractionChecks>() == 0,
                "Presentation-only Room patch must skip unopened Tests and Interactions");
        const auto [rechecked_sources, reused_sources] =
            project->localization_structured_source_work();
        require(rechecked_sources == 1 && reused_sources > 0,
                "Room display-name mutation must update only its own structured Message "
                "contributions while retaining unchanged source contributions");
        const auto& source_work = project->localization_source_work();
        require(source_work.physical_yaml_reads == 0 && source_work.physical_yaml_parses == 0 &&
                    source_work.observed_reuses == reused_sources && source_work.projections == 1 &&
                    ((source_work.full_contract_validations == 1 &&
                      source_work.localization_model_passes == 1 &&
                      source_work.dialogue_cue_passes == 1) ||
                     (source_work.full_contract_validations == 0 &&
                      source_work.localization_model_passes == 0 &&
                      source_work.incremental_message_validations == 1 &&
                      source_work.dialogue_cue_passes == 0)),
                "Room presentation mutation must use verified unchanged YAML generations "
                "with a full validation after Save or changed-Message-only validation");
        const auto edited = project->record_snapshots().at(id);
        const auto data = Json::parse(edited.normalized_json).at("data");
        const auto saved = Json::parse(edited.normalized_baseline_json).at("data");
        require(data.at("displayName") == value && data.at("features") == saved.at("features"),
                "Room text editing must not manufacture Feature membership changes");
        ValidationWorkCounters save_work;
        RoomSessionResult committed;
        {
            ScopedValidationWork measurement(save_work);
            committed = project->save_owners(project->working_revision(), {id}, false,
                                             TransactionDecision::KeepComments);
        }
        require(committed.accepted && committed.snapshot.valid && !committed.snapshot.dirty &&
                    read(room_path).find(value) != std::string::npos,
                "Each scoped Save persists the latest Room name and clears its dirty state");
        require(save_work.get<WorkCounter::ProjectSnapshotAssemblies>() == 2,
                "Scoped Save needs its dirty entry and new persisted-source snapshots");
        ValidationWorkCounters stale_work;
        {
            ScopedValidationWork measurement(stale_work);
            const auto stale = project->patch(project->working_revision() - 1,
                                              {{RoomPatch::Operation::Replace, path, "\"stale\""}});
            require(!stale.accepted &&
                        stale.snapshot.working_revision == project->working_revision(),
                    "Stale-CAS rejection must preserve the current source and revision");
        }
        require(stale_work.get<WorkCounter::ProjectSnapshotAssemblies>() == 1,
                "Rejected stale patch must publish only its unchanged entry snapshot");
    }

    // Save changes the physical observed generation and intentionally revokes
    // the retained localization proof. In a real dirty editing sequence with
    // no intervening Save, the second and later Patches must be incremental.
    auto patch_only = ProjectSession::open(temp.root, error);
    require(patch_only && patch_only->inspect_record(id).accepted,
            "Patch-only Room editing Project must reopen cleanly");
    for (int i = 0; i < 4; ++i) {
        const auto value = "Unsaved incremental " + std::to_string(i);
        const auto changed =
            patch_only->patch(patch_only->working_revision(),
                              {{RoomPatch::Operation::Replace, path, Json(value).to_string()}});
        require(changed.accepted && changed.snapshot.valid && changed.snapshot.dirty,
                "Unsaved Room edits remain accepted without physical Save");
        if (i == 0)
            continue;
        const auto& work = patch_only->localization_source_work();
        require(work.full_contract_validations == 0 && work.localization_model_passes == 0 &&
                    work.incremental_message_validations == 1 &&
                    work.incremental_model_passes == 1 && work.dialogue_cue_passes == 0 &&
                    work.physical_yaml_reads == 0,
                "Consecutive unsaved Room Patches validate only the changed Message");
    }

    auto reopened = ProjectSession::open(temp.root, error);
    require(reopened != nullptr && reopened->inspect_record(id).accepted,
            "Room must reopen after repeated scoped native Saves");
    require(Json::parse(reopened->record_snapshots().at(id).normalized_json)
                    .at("data")
                    .at("displayName") == "Presentation edit 2",
            "Reopening must read the final saved Room display name");

    // Native Project Patch must not dirty a different Room because an editor
    // submitted its fully normalized Slot Claim array. This also exercises
    // the scoped native Save boundary and physical YAML preservation.
    const std::string inventory_owner = "rooms/inventory-workbench";
    const auto inventory_path = temp.root / "records/rooms/inventory-workbench.yaml";
    const auto inventory_bytes = read(inventory_path);
    const auto unrelated_bytes = read(room_path);
    require(reopened->inspect_record(inventory_owner).accepted,
            "Sparse Inventory Room is admitted for native Project Patch");
    const auto inventory_baseline = reopened->record_snapshots().at(inventory_owner);
    const auto original_items = Json::parse(inventory_baseline.normalized_json)
                                    .at("data")
                                    .at("stages")
                                    .at(0)
                                    .at("slotClaims");
    const std::string claim_path = "/rooms/inventory-workbench/data/stages/0/slotClaims";
    const auto revision = reopened->working_revision();
    const auto no_op = reopened->patch(
        revision, {{RoomPatch::Operation::Replace, claim_path, original_items.to_string()}});
    require(no_op.accepted && no_op.affected_records.empty() &&
                no_op.snapshot.working_revision == revision &&
                !reopened->record_snapshots().at(inventory_owner).dirty &&
                read(inventory_path) == inventory_bytes,
            "Normalized nested array no-op neither patches nor dirties the native Project");
    auto edited_items = original_items;
    edited_items[0]["occupants"][0]["visible"] = false;
    const auto changed = reopened->patch(
        revision, {{RoomPatch::Operation::Replace, claim_path, edited_items.to_string()}});
    const auto working = reopened->record_snapshots().at(inventory_owner);
    require(changed.accepted, "Slot claim patch accepted: " + changed.error);
    require(changed.affected_records == std::vector<std::string>{inventory_owner},
            "Slot claim patch affects only Inventory Room");
    require(working.dirty && working.dirty_patches.size() == 1 &&
                (working.dirty_patches.front().path == "/data/stages" ||
                 working.dirty_patches.front().path.starts_with("/data/stages/0/slotClaims")),
            "Slot claim patch retains one Stage-stack dirty attribution");
    auto expected_source = Json::parse(inventory_baseline.source_json);
    expected_source["data"]["stages"][0]["slotClaims"][0]["occupants"][0]["visible"] = false;
    require(Json::parse(working.source_json) == expected_source,
            "Slot claim patch changes only the selected occupant's visibility");
    require(!Json::parse(working.source_json)
                 .at("data")
                 .at("stages")
                 .at(0)
                 .at("slotClaims")
                 .at(1)
                 .at("occupants")
                 .at(0)
                 .contains("visible"),
            "Slot claim patch retains omission of an untouched occupant's visibility");
    require(read(inventory_path) == inventory_bytes && read(room_path) == unrelated_bytes,
            "Native Project Patch does not write physical source before Save");
    const auto save = reopened->save_owners(reopened->working_revision(), {inventory_owner}, false,
                                            TransactionDecision::KeepComments);
    const auto saved_bytes = read(inventory_path);
    require(save.accepted && !reopened->record_snapshots().at(inventory_owner).dirty &&
                saved_bytes != inventory_bytes &&
                saved_bytes.find("visible: false") != std::string::npos &&
                read(room_path) == unrelated_bytes,
            "Scoped native Save writes only the real Interactable edit, never implicit defaults");
    auto cold = ProjectSession::open(temp.root, error);
    require(cold && cold->inspect_record(inventory_owner).accepted &&
                Json::parse(cold->record_snapshots().at(inventory_owner).normalized_json)
                        .at("data")
                        .at("stages")
                        .at(0)
                        .at("slotClaims")
                        .at(0)
                        .at("occupants")
                        .at(0)
                        .at("visible") == false &&
                read(inventory_path) == saved_bytes,
            "Reopening scoped Save retains the exact sparse authored Room");

    // The gate lever is rendered in the Director Room but semantically located
    // in the Workshop. Its dirty manifest fields belong to either Room's Save
    // scope, including while the Director claim is removed but not yet saved.
    const auto lever_edit = cold->patch(
        cold->working_revision(),
        {{RoomPatch::Operation::Replace, "/interactableInstances/gate-lever-1/visible", "false"}});
    require(lever_edit.accepted, "Stage-claimed Instance edit must be accepted");
    const auto includes_lever = [&] {
        const auto paths = cold->resolve_save_units({"record:rooms:scene-director"});
        const auto manifest = paths.find("project");
        return manifest != paths.end() &&
               std::ranges::find(manifest->second, "/interactableInstances/gate-lever-1") !=
                   manifest->second.end();
    };
    require(includes_lever(), "Cold Room Save resolves Stage-claimed Instance");
    require(cold->inspect_record("rooms/scene-director").accepted,
            "Director Room is admitted for claim editing");
    const auto remove_claim = cold->patch(
        cold->working_revision(),
        {{RoomPatch::Operation::Replace, "/rooms/scene-director/data/stages/0/slotClaims", "[]"}});
    require(remove_claim.accepted && includes_lever(),
            "Room Save retains dirty Instance ownership from the saved Stage claims");
}

void single_file_save_intent_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    const std::string owner = "rooms/properties-and-traits";
    const std::string pointer = "/rooms/properties-and-traits/data/displayName";
    const auto physical = temp.root / "records/rooms/properties-and-traits.yaml";
    require(project && project->inspect_record(owner).accepted,
            "Single-file Save fixture must admit an existing Room");
    const auto save_once = [&](std::string_view text, ProjectSession::SaveIntent intent,
                               bool expect_saved_baseline_reuse = false) {
        ValidationWorkCounters patch_work;
        RoomSessionResult patched;
        {
            ScopedValidationWork measurement(patch_work);
            patched =
                project->patch(project->working_revision(),
                               {{RoomPatch::Operation::Replace, pointer, Json(text).to_string()}});
        }
        require(patched.accepted && patched.snapshot.valid && patched.snapshot.dirty,
                "A valid Room edit remains unsaved before explicit Save");
        if (expect_saved_baseline_reuse)
            require(patch_work.get<WorkCounter::ProjectPatchBaselineReuses>() == 1 &&
                        patch_work.get<WorkCounter::ProjectSnapshotAssemblies>() == 1 &&
                        project->localization_source_work().incremental_message_validations == 1 &&
                        project->localization_source_work().full_contract_validations == 0,
                    "First Patch after an explicitly saved Room reuses its source-fenced "
                    "diagnostic and localization baselines");
        ValidationWorkCounters work;
        RoomSessionResult saved;
        {
            ScopedValidationWork measurement(work);
            saved = project->save_owners(project->working_revision(), {owner}, false,
                                         TransactionDecision::KeepComments, {}, {}, std::nullopt,
                                         intent);
        }
        require(saved.accepted && saved.snapshot.valid && !saved.snapshot.dirty &&
                    saved.affected_records == std::vector<std::string>{owner} &&
                    read(physical).find(text) != std::string::npos,
                "Native Save acknowledges the exact persisted Room source");
        return work.get<WorkCounter::TransactionJournalWrites>();
    };
    require(save_once("Fast path persists", ProjectSession::SaveIntent::ExplicitSingleFile) == 0,
            "Explicit solitary existing Room Save never writes a journal");
    require(save_once("Save All persists", ProjectSession::SaveIntent::Journaled, true) == 2,
            "Journaled Save with exactly one dirty Room retains multi-file durability protocol");
    require(save_once("Undo-like return", ProjectSession::SaveIntent::ExplicitSingleFile) == 0,
            "Returning to an earlier value remains independently saveable");
    // Save All with multiple dirty records must still be one journaled group,
    // rather than a series of independently installed single-file writes.
    const std::string second_owner = "rooms/room-lifecycle-start";
    const auto second_physical = temp.root / "records/rooms/room-lifecycle-start.yaml";
    require(project->inspect_record(second_owner).accepted,
            "Multi-owner Save All fixture must admit a second existing Room");
    const auto first_patch =
        project->patch(project->working_revision(),
                       {{RoomPatch::Operation::Replace, pointer, "\"Multi-owner first\""}});
    const auto second_patch = project->patch(
        project->working_revision(),
        {{RoomPatch::Operation::Replace, "/rooms/room-lifecycle-start/data/displayName",
          "\"Multi-owner second\""}});
    require(first_patch.accepted && second_patch.accepted && second_patch.snapshot.dirty,
            "Two independent Rooms are dirty before Save All");
    ValidationWorkCounters grouped_work;
    RoomSessionResult grouped;
    {
        ScopedValidationWork measurement(grouped_work);
        grouped = project->save_owners(project->working_revision(), {owner, second_owner}, false,
                                       TransactionDecision::KeepComments, {}, {}, std::nullopt,
                                       ProjectSession::SaveIntent::Journaled);
    }
    require(grouped.accepted && !grouped.snapshot.dirty &&
                grouped_work.get<WorkCounter::TransactionJournalWrites>() == 2 &&
                read(physical).find("Multi-owner first") != std::string::npos &&
                read(second_physical).find("Multi-owner second") != std::string::npos,
            "Save All with two dirty records commits one durable multi-file journal");
    project.reset();
    auto reopened = ProjectSession::open(temp.root, error);
    require(reopened && reopened->inspect_record(owner).accepted &&
                Json::parse(reopened->record_snapshots().at(owner).normalized_json)
                        .at("data")
                        .at("displayName") == "Multi-owner first" &&
                reopened->inspect_record(second_owner).accepted &&
                Json::parse(reopened->record_snapshots().at(second_owner).normalized_json)
                        .at("data")
                        .at("displayName") == "Multi-owner second",
            "Reopening after fast and grouped Saves reads both committed Room revisions");
    const auto before_external = reopened->patch(
        reopened->working_revision(),
        {{RoomPatch::Operation::Replace, pointer, "\"Saved before external edit\""}});
    require(before_external.accepted,
            "External-change probe patches a valid previously reopened Room");
    const auto committed_before_external = reopened->save_owners(
        reopened->working_revision(), {owner}, false, TransactionDecision::KeepComments, {}, {},
        std::nullopt, ProjectSession::SaveIntent::ExplicitSingleFile);
    require(committed_before_external.accepted, "External-change probe durably Saves Room");
    auto changed_source = read(physical);
    const auto changed_at = changed_source.find("Saved before external edit");
    require(changed_at != std::string::npos, "Probe locates the saved Room text");
    changed_source.replace(changed_at, std::strlen("Saved before external edit"),
                           "External editor changed this");
    write(physical, changed_source);
    ValidationWorkCounters conflict_work;
    RoomSessionResult conflict;
    {
        ScopedValidationWork measurement(conflict_work);
        conflict = reopened->patch(
            reopened->working_revision(),
            {{RoomPatch::Operation::Replace, pointer, "\"Do not overwrite external\""}});
    }
    require(!conflict.accepted &&
                conflict_work.get<WorkCounter::ProjectPatchBaselineReuses>() == 0 &&
                read(physical) == changed_source,
            "External edit invalidates saved-generation snapshot reuse and survives rejection");
}

// Standalone, host-dependent native measurement. Use the same disposable
// Project copy, warm iteration policy and real Save/readback for each owner;
// this is evidence, not a cross-host wall-clock CI gate.
Json profile_presentation_edit(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project && project->inspect_record("rooms/properties-and-traits").accepted,
            "Cannot admit benchmark Room: " + error);
    const auto measure = [&](std::string owner, std::string pointer, std::filesystem::path yaml,
                             ProjectSession::SaveIntent intent =
                                 ProjectSession::SaveIntent::Journaled) {
        std::vector<double> patch_ms, save_ms, combined_ms;
        std::size_t local_rechecked = 0, local_reused = 0;
        std::size_t physical_yaml_opens = 0, physical_yaml_reads = 0, physical_yaml_parses = 0,
                    exact_disk_hashes = 0, observed_reuses = 0, projections = 0, model_passes = 0,
                    cue_passes = 0, patch_file_reads = 0, patch_yaml_parses = 0;
        std::size_t patch_snapshots = 0, save_snapshots = 0, patch_snapshot_micros = 0,
                    save_snapshot_micros = 0;
        std::map<std::string, std::size_t> localization_phases;
        std::size_t incremental_message_validations = 0, incremental_translation_checks = 0,
                    full_contract_validations = 0;
        std::map<std::string, std::size_t> transaction_work;
        for (int i = 0; i < 23; ++i) {
            const auto value = "Native benchmark " + owner + " " + std::to_string(i);
            const auto start = std::chrono::steady_clock::now();
            ValidationWorkCounters patch_work;
            RoomSessionResult patched;
            {
                ScopedValidationWork measurement(patch_work);
                patched = project->patch(
                    project->working_revision(),
                    {{RoomPatch::Operation::Replace, pointer, Json(value).to_string()}});
            }
            const auto patched_at = std::chrono::steady_clock::now();
            require(patched.accepted && patched.snapshot.valid, "Benchmark patch rejected");
            if (owner.starts_with("rooms/")) {
                const auto [checked, reused] = project->localization_structured_source_work();
                if (i > 0) {
                    local_rechecked += checked;
                    local_reused += reused;
                    const auto& work = project->localization_source_work();
                    physical_yaml_opens += work.physical_yaml_opens;
                    physical_yaml_reads += work.physical_yaml_reads;
                    physical_yaml_parses += work.physical_yaml_parses;
                    exact_disk_hashes += work.exact_disk_hashes;
                    observed_reuses += work.observed_reuses;
                    projections += work.projections;
                    model_passes += work.localization_model_passes;
                    cue_passes += work.dialogue_cue_passes;
                    incremental_message_validations += work.incremental_message_validations;
                    incremental_translation_checks += work.incremental_translation_checks;
                    full_contract_validations += work.full_contract_validations;
                    for (const auto& [name, micros] : std::map<std::string, std::size_t>{
                             {"structuredProjection", work.structured_projection_micros},
                             {"fragments", work.fragment_validation_micros},
                             {"mergedModel", work.merged_model_micros},
                             {"contractSerialization", work.contract_serialization_micros},
                             {"contractValidation", work.contract_validation_micros},
                             {"dependentValidation", work.dependent_validation_micros},
                             {"dialogueCues", work.cue_validation_micros}})
                        localization_phases[name] += micros;
                    patch_file_reads += patch_work.get<WorkCounter::FileByteReads>();
                    patch_yaml_parses += patch_work.get<WorkCounter::ParsedYaml>();
                }
            }
            ValidationWorkCounters save_work;
            RoomSessionResult saved;
            {
                ScopedValidationWork measurement(save_work);
                saved = project->save_owners(project->working_revision(), {owner}, false,
                                             TransactionDecision::KeepComments, {}, {},
                                             std::nullopt, intent);
            }
            const auto saved_at = std::chrono::steady_clock::now();
            require(saved.accepted && saved.snapshot.valid && !saved.snapshot.dirty &&
                        read(yaml).find(value) != std::string::npos,
                    "Benchmark scoped Save/readback failed");
            if (i > 0) {
                patch_snapshots += patch_work.get<WorkCounter::ProjectSnapshotAssemblies>();
                save_snapshots += save_work.get<WorkCounter::ProjectSnapshotAssemblies>();
                patch_snapshot_micros += patch_work.get<WorkCounter::ProjectSnapshotMicros>();
                save_snapshot_micros += save_work.get<WorkCounter::ProjectSnapshotMicros>();
                for (const auto& [name, value] : save_work.fields())
                    if (name.starts_with("transaction") || name == "nativeScopedSaveMicros")
                        transaction_work[std::string(name)] += value;
                patch_ms.push_back(
                    std::chrono::duration<double, std::milli>(patched_at - start).count());
                save_ms.push_back(
                    std::chrono::duration<double, std::milli>(saved_at - patched_at).count());
                combined_ms.push_back(
                    std::chrono::duration<double, std::milli>(saved_at - start).count());
            }
        }
        const auto summarize = [](std::vector<double>& samples) {
            std::sort(samples.begin(), samples.end());
            Json summary = Json::object();
            summary["warmCount"] = samples.size();
            summary["medianMs"] = samples[samples.size() / 2];
            summary["p95Ms"] = samples[(95 * samples.size() + 99) / 100 - 1];
            summary["maxMs"] = samples.back();
            return summary;
        };
        Json result = Json::object();
        result["patch"] = summarize(patch_ms);
        result["save"] = summarize(save_ms);
        result["combined"] = summarize(combined_ms);
        result["warmPatchProjectSnapshots"] = patch_snapshots;
        result["warmSaveProjectSnapshots"] = save_snapshots;
        result["warmPatchSnapshotMs"] = patch_snapshot_micros / 1000.0;
        result["warmSaveSnapshotMs"] = save_snapshot_micros / 1000.0;
        Json transaction_counts = Json::object();
        Json transaction_phase_mean_ms = Json::object();
        for (const auto& [name, value] : transaction_work) {
            if (name.ends_with("Micros"))
                transaction_phase_mean_ms[name] = value / (22.0 * 1000.0);
            else
                transaction_counts[name] = value;
        }
        result["transactionPhaseMeanMs"] = std::move(transaction_phase_mean_ms);
        result["transactionWorkTotal"] = std::move(transaction_counts);
        if (owner.starts_with("rooms/")) {
            result["structuredSourcesRechecked"] = local_rechecked;
            result["structuredSourcesReused"] = local_reused;
            result["localizationPhysicalYamlOpens"] = physical_yaml_opens;
            result["localizationPhysicalYamlReads"] = physical_yaml_reads;
            result["localizationPhysicalYamlParses"] = physical_yaml_parses;
            result["localizationExactDiskHashes"] = exact_disk_hashes;
            result["localizationObservedReuses"] = observed_reuses;
            result["localizationProjections"] = projections;
            result["localizationModelPasses"] = model_passes;
            result["localizationCuePasses"] = cue_passes;
            result["localizationIncrementalMessageValidations"] = incremental_message_validations;
            result["localizationIncrementalTranslationChecks"] = incremental_translation_checks;
            result["localizationFullContractValidations"] = full_contract_validations;
            Json localization_phase_means = Json::object();
            for (const auto& [name, micros] : localization_phases)
                localization_phase_means[name] = micros / (22.0 * 1000.0);
            result["localizationPhaseMeanMs"] = std::move(localization_phase_means);
            result["totalPatchFileByteReads"] = patch_file_reads;
            result["totalPatchParsedYaml"] = patch_yaml_parses;
        }
        return result;
    };
    Json output = Json::object();
    output["roomDisplayName"] =
        measure("rooms/properties-and-traits", "/rooms/properties-and-traits/data/displayName",
                temp.root / "records/rooms/properties-and-traits.yaml",
                ProjectSession::SaveIntent::ExplicitSingleFile);
    output["roomDisplayNameJournaled"] =
        measure("rooms/properties-and-traits", "/rooms/properties-and-traits/data/displayName",
                temp.root / "records/rooms/properties-and-traits.yaml");
    output["roomDescription"] = measure("rooms/properties-and-traits",
                                        "/rooms/properties-and-traits/data/description/source/text",
                                        temp.root / "records/rooms/properties-and-traits.yaml",
                                        ProjectSession::SaveIntent::ExplicitSingleFile);
    output["projectTitle"] = measure("project", "/project/name", temp.root / "project.yaml");
    return output;
}

// Unsaved, repeated edits are the editor's actual hot path; Save between
// Patches changes SourceAuthority's observed disk generation and deliberately
// invalidates the retained localization baseline.
Json profile_unsaved_room_patches(const std::filesystem::path& fixture,
                                  std::size_t additional_inspected = 0)
{
    TemporaryProject temp(fixture);
    const auto measure = [&](const std::string& pointer) {
        std::string error;
        auto project = ProjectSession::open(temp.root, error);
        require(project && project->inspect_record("rooms/properties-and-traits").accepted,
                "Cannot profile dirty Room Patches: " + error);
        if (additional_inspected) {
            std::vector<std::string> owners;
            for (const auto& source :
                 std::filesystem::directory_iterator(temp.root / "records/rooms"))
                if (source.is_regular_file() && source.path().extension() == ".yaml" &&
                    source.path().stem() != "properties-and-traits")
                    owners.push_back("rooms/" + source.path().stem().string());
            std::sort(owners.begin(), owners.end());
            require(owners.size() >= additional_inspected,
                    "Requested additional inspected Rooms must exist");
            for (std::size_t i = 0; i < additional_inspected; ++i)
                require(project->inspect_record(owners[i]).accepted,
                        "Additional Room inspection must succeed");
        }
        std::vector<double> samples;
        std::size_t full_contracts = 0, message_checks = 0, translation_checks = 0, yaml_reads = 0,
                    projector_us = 0, fragments_us = 0, model_us = 0, contract_us = 0,
                    dependent_us = 0, cues_us = 0, snapshots_us = 0, snapshot_count = 0,
                    baseline_reuses = 0;
        for (int i = 0; i < 20; ++i) {
            ValidationWorkCounters work;
            const auto start = std::chrono::steady_clock::now();
            RoomSessionResult updated;
            {
                ScopedValidationWork measurement(work);
                updated =
                    project->patch(project->working_revision(),
                                   {{RoomPatch::Operation::Replace, pointer,
                                     Json("Dirty Patch sample " + std::to_string(i)).to_string()}});
            }
            const auto elapsed = std::chrono::steady_clock::now() - start;
            require(updated.accepted && updated.snapshot.valid && updated.snapshot.dirty,
                    "Unsaved Room Patch benchmark failed");
            if (i == 0)
                continue;
            samples.push_back(std::chrono::duration<double, std::milli>(elapsed).count());
            const auto& localization = project->localization_source_work();
            full_contracts += localization.full_contract_validations;
            message_checks += localization.incremental_message_validations;
            translation_checks += localization.incremental_translation_checks;
            yaml_reads += localization.physical_yaml_reads;
            projector_us += localization.structured_projection_micros;
            fragments_us += localization.fragment_validation_micros;
            model_us += localization.merged_model_micros;
            contract_us += localization.contract_validation_micros;
            dependent_us += localization.dependent_validation_micros;
            cues_us += localization.cue_validation_micros;
            snapshots_us += work.get<WorkCounter::ProjectSnapshotMicros>();
            snapshot_count += work.get<WorkCounter::ProjectSnapshotAssemblies>();
            baseline_reuses += work.get<WorkCounter::ProjectPatchBaselineReuses>();
        }
        std::sort(samples.begin(), samples.end());
        Json summary = Json::object();
        summary["warmCount"] = samples.size();
        summary["medianMs"] = samples[samples.size() / 2];
        summary["p95Ms"] = samples[(95 * samples.size() + 99) / 100 - 1];
        summary["maxMs"] = samples.back();
        summary["fullContractValidations"] = full_contracts;
        summary["incrementalMessageValidations"] = message_checks;
        summary["incrementalTranslationChecks"] = translation_checks;
        summary["physicalYamlReads"] = yaml_reads;
        summary["meanStructuredProjectionMs"] = projector_us / (samples.size() * 1000.0);
        summary["meanFragmentsMs"] = fragments_us / (samples.size() * 1000.0);
        summary["meanMergedModelMs"] = model_us / (samples.size() * 1000.0);
        summary["meanContractValidationMs"] = contract_us / (samples.size() * 1000.0);
        summary["meanTranslationDependencyMs"] = dependent_us / (samples.size() * 1000.0);
        summary["meanDialogueCueMs"] = cues_us / (samples.size() * 1000.0);
        summary["meanProjectSnapshotsMs"] = snapshots_us / (samples.size() * 1000.0);
        summary["projectSnapshotAssemblies"] = snapshot_count;
        summary["projectPatchBaselineReuses"] = baseline_reuses;
        return summary;
    };
    Json result = Json::object();
    result["additionalInspected"] = additional_inspected;
    result["roomDisplayName"] = measure("/rooms/properties-and-traits/data/displayName");
    result["roomDescription"] =
        measure("/rooms/properties-and-traits/data/description/source/text");
    return result;
}

// Separate patch-only work classes so a fast presentation edit cannot mask
// the real cost of dependency invalidation or a multi-owner transaction.
Json profile_unsaved_patch_matrix(const std::filesystem::path& fixture,
                                  std::size_t additional_inspected)
{
    Json output = Json::object();
    output["additionalInspected"] = additional_inspected;
    const std::string owner = "rooms/properties-and-traits";
    const std::string display = "/" + owner + "/data/displayName";
    const std::string description = "/" + owner + "/data/description/source/text";
    const std::string target = "/" + owner + "/data/exits/0/target";
    for (const auto& workload : {"roomDisplayName", "roomDescription", "projectTitle",
                                 "roomExitTarget", "roomAndProject", "undoInverse"}) {
        TemporaryProject temp(fixture);
        std::string error;
        auto project = ProjectSession::open(temp.root, error);
        require(project && project->inspect_record(owner).accepted,
                "Patch matrix requires an inspected Room: " + error);
        std::vector<std::string> other_owners;
        for (const auto& source : std::filesystem::directory_iterator(temp.root / "records/rooms"))
            if (source.is_regular_file() && source.path().extension() == ".yaml" &&
                source.path().stem() != "properties-and-traits")
                other_owners.push_back(source.path().stem().string());
        std::sort(other_owners.begin(), other_owners.end());
        require(other_owners.size() >= std::max<std::size_t>(additional_inspected, 2),
                "Patch matrix requires sufficient other Room owners");
        for (std::size_t i = 0; i < additional_inspected; ++i)
            require(project->inspect_record("rooms/" + other_owners[i]).accepted,
                    "Patch matrix additional Room inspection succeeds");

        std::vector<double> timings;
        std::size_t snapshot_count = 0, snapshot_us = 0, record_snapshot_count = 0,
                    affected_count = 0, diagnostic_count = 0, physical_reads = 0,
                    baseline_reuses = 0;
        for (int i = 0; i < 20; ++i) {
            const auto value =
                Json(std::string("Matrix ") + workload + " " + std::to_string(i)).to_string();
            std::vector<RoomPatch> changes;
            if (std::string_view(workload) == "roomDisplayName")
                changes.push_back({RoomPatch::Operation::Replace, display, value});
            else if (std::string_view(workload) == "roomDescription")
                changes.push_back({RoomPatch::Operation::Replace, description, value});
            else if (std::string_view(workload) == "projectTitle")
                changes.push_back({RoomPatch::Operation::Replace, "/project/name", value});
            else if (std::string_view(workload) == "roomExitTarget")
                changes.push_back(
                    {RoomPatch::Operation::Replace, target, Json(other_owners[i % 2]).to_string()});
            else if (std::string_view(workload) == "roomAndProject")
                changes = {{RoomPatch::Operation::Replace, display, value},
                           {RoomPatch::Operation::Replace, "/project/name", value}};
            else {
                const auto prior = project->record_snapshot(owner);
                require(prior.has_value(), "Inverse Patch has a current Room baseline");
                const auto original =
                    Json::parse(prior->source_json).at("data").at("displayName").to_string();
                const auto forward = project->patch(
                    project->working_revision(), {{RoomPatch::Operation::Replace, display, value}});
                require(forward.accepted, "Forward step of inverse Patch succeeds");
                changes.push_back({RoomPatch::Operation::Replace, display, original});
            }
            const auto prior_revision = project->working_revision();
            ValidationWorkCounters work;
            const auto started = std::chrono::steady_clock::now();
            RoomSessionResult patched;
            {
                ScopedValidationWork measurement(work);
                patched = project->patch(prior_revision, changes);
            }
            const auto elapsed = std::chrono::duration<double, std::milli>(
                                     std::chrono::steady_clock::now() - started)
                                     .count();
            require(patched.accepted && patched.snapshot.working_revision == prior_revision + 1,
                    "Patch matrix operation accepted with an incremented revision: " +
                        std::string(workload) + " " + patched.error);
            if (i == 0)
                continue;
            timings.push_back(elapsed);
            snapshot_count += work.get<WorkCounter::ProjectSnapshotAssemblies>();
            snapshot_us += work.get<WorkCounter::ProjectSnapshotMicros>();
            record_snapshot_count += work.get<WorkCounter::RecordSnapshotAssemblies>();
            physical_reads += work.get<WorkCounter::FileByteReads>() +
                              work.get<WorkCounter::TransactionSourceReads>();
            affected_count += patched.affected_records.size();
            diagnostic_count += patched.snapshot.diagnostics.size();
            baseline_reuses += work.get<WorkCounter::ProjectPatchBaselineReuses>();
        }
        std::sort(timings.begin(), timings.end());
        Json summary = Json::object();
        summary["warmCount"] = timings.size();
        summary["medianMs"] = timings[9];
        summary["p95Ms"] = timings[18];
        summary["projectSnapshotAssemblies"] = snapshot_count;
        summary["meanSnapshotAssemblyMs"] = snapshot_us / (timings.size() * 1000.0);
        summary["recordSnapshotAssemblies"] = record_snapshot_count;
        summary["baselineReuses"] = baseline_reuses;
        summary["physicalFileByteReadCalls"] = physical_reads;
        summary["meanAffectedOwners"] = affected_count / double(timings.size());
        summary["meanDiagnostics"] = diagnostic_count / double(timings.size());
        output[workload] = std::move(summary);
    }
    return output;
}

Json roundtrip(const std::filesystem::path& fixture, bool verify)
{
    TemporaryProject temp(fixture);
    const auto file = temp.root / "project.yaml";
    std::filesystem::create_directories(temp.root / ".noveltea" / "editor");
    write(temp.root / ".noveltea" / "editor" / "state.json", "{}\n");
    std::filesystem::create_directories(temp.root / "workflows");
    write(temp.root / "workflows" / "sample.json", "{}\n");
    std::filesystem::create_directories(temp.root / "notes");
    write(temp.root / "notes" / "LICENSE.md", "Local author notice.\n");
    write(temp.root / "notes" / "scratch.txt", "Untracked note.\n");
    auto before = read(file);
    const auto notices = before.find("distributionNotices: []");
    if (notices != std::string::npos) {
        before.replace(notices, std::strlen("distributionNotices: []"),
                       "distributionNotices:\n    - path: notes/LICENSE.md");
    } else {
        const auto settings = before.find("\nsettings:\n");
        require(settings != std::string::npos, "Fixture needs Project settings");
        before.insert(settings + std::strlen("\nsettings:\n"),
                      "  distributionNotices:\n    - path: notes/LICENSE.md\n");
    }
    const auto original = "  name: Feature Lab\n";
    const auto at = before.find(original);
    require(at != std::string::npos, "Cannot annotate source manifest");
    auto annotated = before;
    annotated.replace(at, std::strlen(original), "  name: Feature Lab # name note\n");
    write(file, "# project note\n" + annotated);

    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Project admission failed: " + error);
    const auto first = project->snapshot();
    require(first.valid && !first.dirty && first.diagnostics.empty(),
            "Canonical Project must admit with normalized data");
    require(Json::parse(first.normalized_json).at("schema") == "noveltea.project.workspace",
            "Current workspace-v1 schema retained");
    bool tracked = false, source = false, ignored = false, locale = false, notice = false,
         untracked = false;
    for (const auto& file_info : project->file_inventory()) {
        tracked |=
            file_info.path == "project.yaml" && file_info.kind == ProjectFileKind::TrackedSource;
        source |= file_info.path.starts_with("scripts/") &&
                  file_info.kind == ProjectFileKind::ProjectSource;
        ignored |= file_info.path == ".noveltea/editor/state.json" &&
                   file_info.kind == ProjectFileKind::IgnoredState;
        locale |= file_info.path.starts_with("i18n/locales/") &&
                  file_info.kind == ProjectFileKind::TrackedSource;
        notice |= file_info.path == "notes/LICENSE.md" &&
                  file_info.kind == ProjectFileKind::ProjectSource;
        untracked |= file_info.path == "notes/scratch.txt" &&
                     file_info.kind == ProjectFileKind::UntrackedFile;
    }
    require(tracked && source && ignored && locale && notice && untracked,
            "File inventory separates tracked, referenced, untracked and ignored source paths");
    const auto unchanged = read(file);
    const auto editor_before = read(temp.root / "editor.yaml");
    const auto room_before = read(temp.root / "records/rooms/room-lifecycle-roundtrip.yaml");
    const auto localization_before = read(temp.root / "i18n/project.yaml");
    const auto note_before = read(temp.root / "notes/LICENSE.md");
    const auto failed =
        project->patch(0, {{RoomPatch::Operation::Replace, "/project/name", "\"Bad\""},
                           {RoomPatch::Operation::Remove, "/missing", ""}});
    require(!failed.accepted && !project->snapshot().dirty,
            "Atomic mutation fails without partial working changes");
    const auto edited = project->patch(
        0, {{RoomPatch::Operation::Replace, "/project/name", "\"Native Project\""},
            {RoomPatch::Operation::Replace, "/settings/display/barColor", "\"#ffffff\""},
            {RoomPatch::Operation::Replace, "/entrypoint/kind", "\"scene\""},
            {RoomPatch::Operation::Replace, "/entrypoint/id", "\"background-clock-a\""},
            {RoomPatch::Operation::Replace, "/export/runtime/includeTests", "false"},
            {RoomPatch::Operation::Replace, "/export/profiles/0/includeDebugSymbols", "false"}});
    require(edited.accepted && edited.snapshot.valid && edited.snapshot.dirty &&
                edited.affected_records == std::vector<std::string>{"project"} &&
                read(file) == unchanged,
            "Project and Export generic patch changes one working generation only");
    require(!project->patch(0, {{RoomPatch::Operation::Replace, "/project/name", "\"stale\""}})
                 .accepted,
            "Stale working revision rejected");
    const auto invalid =
        project->patch(1, {{RoomPatch::Operation::Replace, "/inventories/0/id", "\"wrong\""}});
    require(invalid.accepted && !invalid.snapshot.valid &&
                !project->save(first.disk_source_revision).accepted && read(file) == unchanged,
            "Invalid inventory cannot persist to current manifest");
    const auto repaired =
        project->patch(2, {{RoomPatch::Operation::Replace, "/inventories/0/id", "\"inventory\""}});
    require(repaired.accepted && repaired.snapshot.valid && !repaired.diagnostics_removed.empty(),
            "Invalid manifest can be repaired");
    const auto saved = project->save(noveltea::core::xxh3_128_revision(unchanged));
    require(saved.accepted && saved.snapshot.valid && !saved.snapshot.dirty &&
                saved.snapshot.disk_source_revision != first.disk_source_revision &&
                saved.snapshot.working_revision == 3,
            "Save advances exact disk revision but not working revision");
    const auto after = read(file);
    require(read(temp.root / "editor.yaml") == editor_before &&
                read(temp.root / "records/rooms/room-lifecycle-roundtrip.yaml") == room_before &&
                read(temp.root / "i18n/project.yaml") == localization_before &&
                read(temp.root / "notes/LICENSE.md") == note_before,
            "Manifest Save never rewrites independently owned tracked or referenced source");
    require(after.starts_with("# project note\n"), "Project header comment retained");
    require(after.find("# name note") != std::string::npos, "Project field comment retained");
    require(after.find("name: \"Native Project\"") != std::string::npos ||
                after.find("name: Native Project") != std::string::npos,
            "Project name is written with correct YAML syntax");
    require(after.find("defaultLocale: en") != std::string::npos,
            "Unrelated export localization is retained");
    auto reopened = ProjectSession::open(temp.root, error);
    require(reopened && reopened->snapshot().normalized_json == saved.snapshot.normalized_json,
            "Reopening returns identical normalized manifest");

    if (verify) {
        const auto contains = [](const std::vector<std::string>& paths, std::string_view path) {
            return std::find(paths.begin(), paths.end(), path) != paths.end();
        };
        const auto first_observation = project->observe_sources();
        require(first_observation.authoritative && first_observation.unchanged,
                "Project session starts with an exact physical source baseline");
        auto other_session = ProjectSession::open(temp.root, error);
        require(other_session && other_session->observe_sources().unchanged,
                "Separate consumers own independent physical source authority");

        const auto observed_room = temp.root / "records/rooms/room-lifecycle-roundtrip.yaml";
        auto changed_room = room_before;
        const auto id_offset = changed_room.find("room-lifecycle-roundtrip");
        require(id_offset != std::string::npos, "Room fixture has identity to modify");
        changed_room[id_offset + std::strlen("room-lifecycle-roundtri")] = 'q';
        const auto original_time = std::filesystem::last_write_time(observed_room);
        write(observed_room, changed_room);
        std::filesystem::last_write_time(observed_room, original_time);
        project->source_watch_hint("records/rooms/room-lifecycle-roundtrip.yaml");
        const auto changed_source = project->observe_sources();
        require(
            changed_source.authoritative &&
                contains(changed_source.delta.changed,
                         "records/rooms/room-lifecycle-roundtrip.yaml") &&
                contains(changed_source.watch_paths, "records/rooms/room-lifecycle-roundtrip.yaml"),
            "Equal-size equal-mtime physical edit is proven from exact bytes");
        require(contains(other_session->observe_sources().delta.changed,
                         "records/rooms/room-lifecycle-roundtrip.yaml"),
                "Independent watcher does not share or consume other session's deltas");
        write(observed_room, room_before);
        require(contains(project->observe_sources().delta.changed,
                         "records/rooms/room-lifecycle-roundtrip.yaml"),
                "Restoring prior bytes is still a new physical revision observation");

        const auto added_room = temp.root / "records/rooms/watch-created.yaml";
        write(added_room, "id: watch-created\n");
        require(
            contains(project->observe_sources().delta.added, "records/rooms/watch-created.yaml"),
            "Missed create notification still discovered in tracked source directory");
        std::filesystem::remove(added_room);
        require(
            contains(project->observe_sources().delta.removed, "records/rooms/watch-created.yaml"),
            "Tracked removal is reported explicitly");

        const auto missing_file = temp.root / "traits.yaml";
        const auto traits_source = read(missing_file);
        std::filesystem::remove(missing_file);
        require(contains(project->observe_sources().delta.removed, "traits.yaml"),
                "Missing fixed tracked source is a proven removal, not a stale snapshot");
        write(missing_file, traits_source);
        require(contains(project->observe_sources().delta.added, "traits.yaml"),
                "Restored fixed source is rediscovered");

        const auto asset_record = temp.root / "records/assets/watch-asset.yaml";
        const auto asset_source = temp.root / "external/custom.bin";
        std::filesystem::create_directories(asset_source.parent_path());
        write(asset_source, std::string_view("\0asset", 6));
        write(asset_source.parent_path() / "unrelated.bin", "unrelated\n");
        write(asset_record, "id: watch-asset\ndata:\n  source:\n    path: external/custom.bin\n");
        auto asset_added = project->observe_sources();
        require(asset_added.authoritative &&
                    contains(asset_added.delta.added, "records/assets/watch-asset.yaml") &&
                    contains(asset_added.delta.added, "external/custom.bin"),
                "Asset reference discovers binary outside the assets directory without root sweep");
        write(asset_source.parent_path() / "unrelated.bin", "elsewhere\n");
        require(project->observe_sources().unchanged,
                "Unrelated binary/root file does not enter source authority");
        write(asset_source, "new asset bytes");
        require(contains(project->observe_sources().delta.changed, "external/custom.bin"),
                "Changed referenced binary is verified by exact-byte revision");
        std::filesystem::remove(asset_source);
        require(contains(project->observe_sources().delta.removed, "external/custom.bin"),
                "Missing referenced Asset source is not considered unchanged");
        write(asset_record, "id: watch-asset\ndata:\n  source:\n    path: external/new.bin\n");
        write(asset_source.parent_path() / "new.bin", "new\n");
        auto rerouted = project->observe_sources();
        require(rerouted.authoritative && contains(rerouted.delta.added, "external/new.bin") &&
                    !contains(rerouted.delta.added, "external/custom.bin"),
                "Changing an Asset reference rebuilds dynamic source membership");
        write(asset_record, "id: [\n");
        auto unprovable = project->observe_sources();
        require(!unprovable.authoritative && unprovable.scoped_authority &&
                    unprovable.error.empty() && !unprovable.unchanged &&
                    !unprovable.invalid_sources.empty() &&
                    unprovable.invalid_sources.front().path == "records/assets/watch-asset.yaml" &&
                    contains(unprovable.delta.changed, "records/assets/watch-asset.yaml") &&
                    !contains(unprovable.delta.removed, "external/new.bin"),
                "Known invalid Asset is an exact observed source, not globally proven valid");
        write(asset_source.parent_path() / "new.bin", "new physical bytes\n");
        const auto referenced_during_invalid = project->observe_sources();
        require(referenced_during_invalid.scoped_authority &&
                    contains(referenced_during_invalid.delta.changed, "external/new.bin"),
                "An invalid Asset retains previous verified binary references for observation");
        const auto source_name_before = project->snapshot();
        const auto independent_project_edit = project->patch(
            source_name_before.working_revision,
            {{RoomPatch::Operation::Replace, "/project/name", "\"Saved With Invalid Asset\""}});
        require(independent_project_edit.accepted,
                "Unrelated manifest edit remains possible during attributable Asset invalidity");
        const auto scoped_save = project->save(source_name_before.disk_source_revision);
        require(scoped_save.accepted && !scoped_save.snapshot.dirty &&
                    read(file).find("Saved With Invalid Asset") != std::string::npos &&
                    read(asset_record) == "id: [\n",
                "Attributable invalid Asset must not block independent scoped manifest Save");
        const auto while_invalid = project->observe_sources();
        require(while_invalid.scoped_authority && !while_invalid.authoritative &&
                    !while_invalid.invalid_sources.empty() && !while_invalid.unchanged,
                "Scoped invalidity remains visible after unrelated Save and a quiet watch pass");
        const auto good_project_source = read(file);
        write(file, "settings: [\n");
        const auto globally_uncertain = project->observe_sources();
        require(!globally_uncertain.authoritative && !globally_uncertain.scoped_authority &&
                    globally_uncertain.full_rescan &&
                    !project->save(scoped_save.snapshot.disk_source_revision).accepted,
                "Malformed Project manifest remains a global source-authority failure");
        write(file, good_project_source);
        require(project->observe_sources().scoped_authority,
                "Restored Project manifest permits scoped observation again");
        std::filesystem::remove(asset_record);
        auto recovered = project->observe_sources();
        require(recovered.authoritative && recovered.invalid_sources.empty() &&
                    contains(recovered.delta.removed, "records/assets/watch-asset.yaml"),
                "Repair clears scoped invalidity and restores complete authority");
        std::filesystem::remove_all(asset_source.parent_path());
        require(project->observe_sources().unchanged,
                "Removed unreferenced binary subtree is ignored");

        const auto watched_directory = temp.root / "scripts/watch-directory";
        std::filesystem::create_directory(watched_directory);
        write(watched_directory / "before.lua", "return 1\n");
        require(
            contains(project->observe_sources().delta.added, "scripts/watch-directory/before.lua"),
            "New source subdirectory is discovered without a root scan");
        std::filesystem::rename(watched_directory, temp.root / "notes/moved-watch-directory");
        std::filesystem::create_directory(watched_directory);
        write(watched_directory / "after.lua", "return 2\n");
        const auto replaced_directory = project->observe_sources();
        require(
            replaced_directory.authoritative &&
                contains(replaced_directory.delta.removed, "scripts/watch-directory/before.lua") &&
                contains(replaced_directory.delta.added, "scripts/watch-directory/after.lua"),
            "Replaced source directory recovers old removals and new source membership");
        std::filesystem::remove_all(watched_directory);
        std::filesystem::remove_all(temp.root / "notes/moved-watch-directory");
        require(
            contains(project->observe_sources().delta.removed, "scripts/watch-directory/after.lua"),
            "Removed source directory cannot retain a stale watched child");

        project->source_watch_coverage_lost();
        const auto before_lost_watch = project->snapshot();
        const auto observer_patch =
            project->patch(before_lost_watch.working_revision,
                           {{RoomPatch::Operation::Replace, "/project/name", "\"Own Write\""}});
        require(observer_patch.accepted &&
                    !project->save(before_lost_watch.disk_source_revision).accepted,
                "Uncertain watcher authority blocks a Save without losing dirty working values");
        auto resumed = project->observe_sources();
        require(resumed.authoritative && resumed.full_rescan && resumed.unchanged,
                "Lost watcher or resume forces a complete revision proof without false deltas");

        require(project->snapshot().dirty, "Blocked Save retains dirty working source");
        const auto own_saved = project->save(before_lost_watch.disk_source_revision);
        require(own_saved.accepted && project->observe_sources().unchanged,
                "Own-write matching exact source revision is a watcher no-op");
        require(contains(other_session->observe_sources().delta.changed, "project.yaml"),
                "Second independent owner still observes first owner's physical Save");

#ifndef _WIN32
        std::filesystem::create_directories(temp.root / "scripts/shared-helper");
        write(temp.root / "scripts/shared-helper/extra.lua", "return {}\n");
        std::filesystem::create_directory_symlink("shared-helper", temp.root / "scripts/alias");
        auto with_alias = ProjectSession::open(temp.root, error);
        require(with_alias != nullptr, "In-root source directory symlink must be admitted");
        bool alias_indexed = false;
        for (const auto& file_info : with_alias->file_inventory())
            alias_indexed |= file_info.path == "scripts/alias/extra.lua" &&
                             file_info.kind == ProjectFileKind::ProjectSource;
        require(alias_indexed, "In-root source aliases retain Project-relative source identity");
        std::filesystem::remove(temp.root / "scripts/alias");
        std::filesystem::create_directory_symlink(fixture / "scripts", temp.root / "scripts/alias");
        const auto escaped_parent = with_alias->observe_sources();
        require(!escaped_parent.authoritative && !escaped_parent.scoped_authority &&
                    escaped_parent.full_rescan,
                "Replacing a verified source parent with an out-of-root symlink revokes authority");
        std::filesystem::remove(temp.root / "scripts/alias");
        std::filesystem::create_directory_symlink("shared-helper", temp.root / "scripts/alias");
        require(with_alias->observe_sources().unchanged,
                "Restoring an in-root directory alias recovers physical observation");
        std::filesystem::remove(temp.root / "scripts/shared-helper/extra.lua");
        std::filesystem::create_symlink(fixture / "project.yaml",
                                        temp.root / "scripts/shared-helper/extra.lua");
        const auto escaped_leaf = with_alias->observe_sources();
        require(!escaped_leaf.authoritative && !escaped_leaf.scoped_authority &&
                    escaped_leaf.full_rescan,
                "Replacing a verified source leaf with an out-of-root symlink revokes authority");
        std::filesystem::remove(temp.root / "scripts/shared-helper/extra.lua");
        write(temp.root / "scripts/shared-helper/extra.lua", "return {}\n");
        require(with_alias->observe_sources().unchanged,
                "Restoring an in-root source leaf recovers physical observation");
        std::filesystem::remove(temp.root / "scripts/alias");
        std::filesystem::create_directory_symlink(".", temp.root / "scripts/cycle");
        require(!ProjectSession::open(temp.root, error),
                "Recursive source directory symlink must fail closed");
        std::filesystem::remove(temp.root / "scripts/cycle");
        std::filesystem::remove_all(temp.root / "scripts/shared-helper");
#endif
        write(temp.root / "project.json", "{}");
        require(!ProjectSession::open(temp.root, error) &&
                    error.find("Retired") != std::string::npos,
                "Retired manifest JSON blocks current workspace admission");
        std::filesystem::remove(temp.root / "project.json");
        auto broken = after;
        broken.replace(broken.find("schemaVersion: 1"), std::strlen("schemaVersion: 1"),
                       "schemaVersion: 2");
        write(file, broken);
        require(!ProjectSession::open(temp.root, error), "Other workspace versions fail closed");
        write(file, after);
        write(temp.root / "editor.yaml", "# broken\n: [");
        require(!ProjectSession::open(temp.root, error),
                "Malformed contextual tracked source fails closed");
        write(temp.root / "editor.yaml", "[]\n");
        require(!ProjectSession::open(temp.root, error),
                "Non-object tracked fragment fails closed even when syntactically valid YAML");
        write(temp.root / "editor.yaml", read(fixture / "editor.yaml"));
        std::filesystem::create_directories(temp.root / "records/rooms/nested");
        require(!ProjectSession::open(temp.root, error),
                "Noncanonical nested record directory fails closed");
        std::filesystem::remove(temp.root / "records/rooms/nested");
        std::filesystem::remove(temp.root / "records/layouts/lab-pause/layout.rml");
        require(!ProjectSession::open(temp.root, error),
                "Missing declared Layout source companion fails closed");
        std::filesystem::remove(temp.root / "records/layouts/lab-pause/layout.yaml");
        require(!ProjectSession::open(temp.root, error),
                "A Layout companion without its canonical metadata blocks Project admission");
    }
    Json result = Json::object();
    result.insert_or_assign("beforeSource", unchanged);
    result.insert_or_assign("savedSource", after);
    result.insert_or_assign("workingValue", Json::parse(saved.snapshot.source_json));
    result.insert_or_assign("nativeNormalized", Json::parse(saved.snapshot.normalized_json));
    result.insert_or_assign("nativeValid", saved.snapshot.valid);
    result.insert_or_assign("revision", saved.snapshot.working_revision);
    Json affected = Json::array();
    for (const auto& record : edited.affected_records)
        affected.push_back(record);
    result.insert_or_assign("affectedRecords", std::move(affected));
    return result;
}

void traits_editor_roundtrip(const std::filesystem::path& fixture)
{
    {
        TemporaryProject sparse(fixture);
        const auto path = sparse.root / "editor.yaml";
        write(path, "# tracked editor comment\nchapters: {} # chapter note\n"
                    "tags: {} # tag note\nrecordMetadata: {} # metadata note\n");
        std::string open_error;
        auto session = ProjectSession::open(sparse.root, open_error);
        require(session != nullptr, "Valid sparse editor metadata admits: " + open_error);
        const std::vector<RoomPatch> populate{
            {RoomPatch::Operation::Add, "/editor/tags/records/review",
             R"({"name":"Review","color":"#00aacc"})"},
            {RoomPatch::Operation::Add, "/editor/chapters/records/chapter-one",
             R"({"id":"chapter-one","label":"Chapter One"})"},
            {RoomPatch::Operation::Add,
             "/editor/recordMetadata/rooms/room-lifecycle-roundtrip/tags/0", "\"review\""}};
        const auto populated = session->patch(0, populate);
        require(populated.accepted && populated.snapshot.valid,
                "Generic Add materializes omitted editor defaults and record metadata namespace");
        const auto undone = session->patch(
            1, {{RoomPatch::Operation::Remove, "/editor/tags/records/review", ""},
                {RoomPatch::Operation::Remove, "/editor/chapters/records/chapter-one", ""},
                {RoomPatch::Operation::Remove,
                 "/editor/recordMetadata/rooms/room-lifecycle-roundtrip/tags/0", ""}});
        require(undone.accepted && !undone.snapshot.dirty,
                "Undo of sparse editor Adds restores omitted parent containers exactly");
        const auto redone = session->patch(2, populate);
        require(redone.accepted && redone.snapshot.valid,
                "Reapplying sparse editor additions yields a valid working Project");
        const auto saved =
            session->save_owners(3, {"editor"}, false, TransactionDecision::KeepComments,
                                 {{"editor", {"/tags", "/recordMetadata"}}});
        require(saved.accepted && session->record_snapshots().at("editor").dirty &&
                    read(path).find("chapter-one") == std::string::npos &&
                    read(path).starts_with("# tracked editor comment\n") &&
                    read(path).find("# chapter note") != std::string::npos &&
                    read(path).find("# tag note") != std::string::npos &&
                    read(path).find("# metadata note") != std::string::npos,
                "Scoped Save of sparse editor owners preserves unsaved Chapters and comments");
    }
    TemporaryProject temp(fixture);
    const auto traits_path = temp.root / "traits.yaml";
    const auto editor_path = temp.root / "editor.yaml";
    const auto manifest_before = read(temp.root / "project.yaml");
    const auto traits_before = read(traits_path);
    const auto editor_before = read(editor_path);
    write(traits_path, "# preserved Traits heading\n" + traits_before);
    write(editor_path, "# preserved organization heading\n" + editor_before);
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Tracked Traits and editor organization admit: " + error);
    require(project->record_snapshots().empty(),
            "Project admission does not eagerly materialize tracked working owners");
    require(project->inspect_record("traits").accepted &&
                project->inspect_record("editor").accepted,
            "Traits and editor metadata can be inspected independently after Project admission");
    const auto baseline = project->record_snapshots();
    require(baseline.contains("traits") && baseline.contains("editor") &&
                baseline.at("traits").valid && baseline.at("editor").valid &&
                Json::parse(baseline.at("traits").normalized_json).contains("lab-layered") &&
                Json::parse(baseline.at("editor").normalized_json).contains("recordMetadata"),
            "Distinct tracked sources expose independently validated, normalized owners");
    auto duplicates = Json::parse(baseline.at("traits").source_json);
    auto& definition = duplicates.at("lab-layered");
    definition.at("ownerKinds").push_back("interactable");
    definition.at("properties").push_back(definition.at("properties").at(0));
    const auto duplicate_check =
        validate_record("WorkspaceTraitDeclarations", duplicates.to_string());
    const auto has_diagnostic = [&](std::string_view code) {
        return std::any_of(duplicate_check.diagnostics.begin(), duplicate_check.diagnostics.end(),
                           [&](const Diagnostic& entry) { return entry.code == code; });
    };
    require(!duplicate_check.accepted && has_diagnostic("semantic.trait.definition"),
            "Duplicate Trait owner kinds and Properties are rejected by native refinements");
    auto invalid_default = Json::parse(baseline.at("traits").source_json);
    invalid_default.at("lab-layered").at("properties").at(0).at("defaultValue") = 42;
    const auto default_check =
        validate_record("WorkspaceTraitDeclarations", invalid_default.to_string());
    require(!default_check.accepted &&
                std::any_of(default_check.diagnostics.begin(), default_check.diagnostics.end(),
                            [](const Diagnostic& entry) {
                                return entry.code == "semantic.trait.property";
                            }),
            "Incompatible Trait Property defaults diagnose at the native semantic boundary");

    const auto local_state =
        project->patch(0, {{RoomPatch::Operation::Add, "/editor/recovery", "{}"}});
    require(!local_state.accepted && !project->snapshot().dirty,
            "Ignored local editor recovery is not accepted into tracked editor.yaml");

    const auto wrong_trait = project->patch(
        0, {{RoomPatch::Operation::Replace, "/traits/lab-layered/id", "\"other-id\""}});
    require(
        wrong_trait.accepted && !wrong_trait.snapshot.valid &&
            !project->save_owners(1, {"traits"}, false, TransactionDecision::KeepComments).accepted,
        "Trait map-key mismatch is a diagnosable unsaved error, never a persisted value");
    const auto repaired = project->patch(
        1, {{RoomPatch::Operation::Replace, "/traits/lab-layered/id", "\"lab-layered\""}});
    require(repaired.accepted && repaired.snapshot.valid && !repaired.snapshot.dirty,
            "Restoring a Trait ID clears its semantic diagnostics");
    const auto edited = project->patch(
        2, {{RoomPatch::Operation::Replace, "/traits/lab-layered/label", "\"Native Trait\""},
            {RoomPatch::Operation::Add, "/editor/tags/records/review",
             R"({"name":"Review","color":"#00aacc"})"},
            {RoomPatch::Operation::Add, "/editor/recordMetadata/rooms",
             R"({"room-lifecycle-roundtrip":{"tags":["review"]}})"}});
    require(edited.accepted && edited.snapshot.valid &&
                edited.affected_records == std::vector<std::string>({"editor", "traits"}),
            "Traits and tagged organization edit through one generic atomic Project batch");
    const auto tags_saved = project->save_owners(
        3, {"editor"}, false, TransactionDecision::KeepComments, {{"editor", {"/tags"}}});
    require(tags_saved.accepted &&
                tags_saved.affected_records == std::vector<std::string>{"editor"} &&
                project->record_snapshots().at("editor").dirty &&
                project->record_snapshots().at("traits").dirty,
            "Tag Save leaves metadata in the same physical file and Traits independently dirty");
    require(read(editor_path).find("review") != std::string::npos,
            "Tag Save publishes the new Tag into editor.yaml");
    require(read(editor_path).find("room-lifecycle-roundtrip") == std::string::npos,
            "Tag Save does not publish independently dirty record metadata");
    require(read(traits_path) == "# preserved Traits heading\n" + traits_before,
            "Tag Save does not rewrite the independently dirty Traits source");

    const auto remainder =
        project->save_owners(4, {"editor", "traits"}, false, TransactionDecision::KeepComments,
                             {{"editor", {"/recordMetadata"}}});
    require(remainder.accepted && !remainder.snapshot.dirty,
            "Remaining editor metadata and Traits commit together without rewriting tags");
    require(read(editor_path).starts_with("# preserved organization heading\n") &&
                read(traits_path).starts_with("# preserved Traits heading\n") &&
                read(temp.root / "project.yaml") == manifest_before,
            "Tracked source comments and unrelated Project manifest survive separate Save units");
    auto reopened = ProjectSession::open(temp.root, error);
    require(reopened != nullptr, "Saved tracked sources can be reopened: " + error);
    require(reopened->inspect_record("traits").accepted &&
                reopened->inspect_record("editor").accepted &&
                reopened->record_snapshots().at("traits").normalized_json ==
                    project->record_snapshots().at("traits").normalized_json &&
                reopened->record_snapshots().at("editor").normalized_json ==
                    project->record_snapshots().at("editor").normalized_json,
            "Reopened Traits and editor metadata agree with saved native effective values");

    write(traits_path, "invalid-key:\n  id: different\n");
    require(!ProjectSession::open(temp.root, error),
            "Invalid or structurally mismatched Traits cannot be admitted as tracked source");
    write(traits_path, traits_before);
    write(editor_path, editor_before + "recovery: {}\n");
    require(!ProjectSession::open(temp.root, error),
            "Tracked editor.yaml rejects an ignored local recovery field");
    write(editor_path, "chapters:\n  records: {}\n  assignments: {}\ntags:\n  records: {}\n"
                       "recordMetadata:\n  rooms:\n    __proto__:\n      tags: []\n");
    require(!ProjectSession::open(temp.root, error),
            "Tracked record metadata rejects prototype keys as the TypeScript workspace does");
}
void property_semantics_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    // The canonical Trait ID is present only after decoding a quoted YAML
    // escape. Searching raw physical bytes must never prune this dependent.
    const auto escaped_source = temp.root / "records/interactables/lab-specimen.yaml";
    auto escaped_bytes = read(escaped_source);
    const auto escaped_at = escaped_bytes.find("  - lab-layered");
    require(escaped_at != std::string::npos, "Trait dependency fixture is present");
    escaped_bytes.replace(escaped_at, std::string("  - lab-layered").size(),
                          R"(  - "lab-\u006cayered")");
    write(escaped_source, escaped_bytes);
    auto unopened = ProjectSession::open(temp.root, error);
    require(unopened != nullptr, "Unopened dependency fixture can be admitted");
    const auto dependent = unopened->patch(
        0,
        {{RoomPatch::Operation::Replace, "/traits/lab-layered/properties/0/type", "\"number\""},
         {RoomPatch::Operation::Replace, "/traits/lab-layered/properties/0/defaultValue", "42"}});
    require(dependent.accepted && !dependent.snapshot.valid &&
                std::any_of(
                    dependent.snapshot.diagnostics.begin(), dependent.snapshot.diagnostics.end(),
                    [](const Diagnostic& issue) {
                        return issue.path == "/interactables/lab-specimen/defaultProperties";
                    }) &&
                !unopened->record_snapshots().contains("interactables/lab-specimen"),
            "Trait edits validate unopened dependent owners without inspecting them");
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Variable and Trait fixture opens: " + error);
    require(project->inspect_record("variables/board-stock").accepted &&
                project->inspect_record("interactables/lab-specimen").accepted,
            "Variable and attached Trait owner are lazily inspectable");
    const auto valid = project->snapshot();
    if (!valid.valid)
        for (const auto& diagnostic : valid.diagnostics)
            std::cerr << "Baseline property diagnostic: " << diagnostic.path << " "
                      << diagnostic.code << " " << diagnostic.message << '\n';
    require(valid.valid, "Baseline typed Variable and Trait owner validate");

    const auto incompatible = project->patch(
        0, {{RoomPatch::Operation::Replace, "/variables/board-stock/data/value", "\"wrong\""}});
    require(incompatible.accepted && !incompatible.snapshot.valid &&
                std::any_of(incompatible.snapshot.diagnostics.begin(),
                            incompatible.snapshot.diagnostics.end(),
                            [](const Diagnostic& item) {
                                return item.path == "/variables/board-stock/data/value";
                            }),
            "Invalid Variable Value stays dirty and reports a precise diagnostic");
    require(
        !project
             ->save_owners(1, {"variables/board-stock"}, false, TransactionDecision::KeepComments)
             .accepted,
        "Invalid Variable cannot be persisted");
    const auto recovered = project->patch(
        1, {{RoomPatch::Operation::Replace, "/variables/board-stock/data/value", "0"}});
    require(recovered.accepted && recovered.snapshot.valid && !recovered.snapshot.dirty &&
                !recovered.diagnostics_removed.empty(),
            "Repairing Variable restores validity without rewriting disk");

    const auto changed_trait = project->patch(
        2,
        {{RoomPatch::Operation::Replace, "/traits/lab-layered/properties/0/type", "\"number\""},
         {RoomPatch::Operation::Replace, "/traits/lab-layered/properties/0/defaultValue", "42"}});
    require(changed_trait.accepted && !changed_trait.snapshot.valid &&
                std::any_of(changed_trait.snapshot.diagnostics.begin(),
                            changed_trait.snapshot.diagnostics.end(),
                            [](const Diagnostic& item) {
                                return item.path == "/interactables/lab-specimen/defaultProperties";
                            }),
            "Changing a Trait contract revalidates previously inspected dependent owners");
    require(!project->save_owners(3, {"traits"}, false, TransactionDecision::KeepComments).accepted,
            "Saving a Trait cannot publish an incompatible inspected dependent owner");
    const auto repaired_trait = project->patch(
        3, {{RoomPatch::Operation::Replace, "/traits/lab-layered/properties/0/type", "\"string\""},
            {RoomPatch::Operation::Replace, "/traits/lab-layered/properties/0/defaultValue",
             "\"trait-default\""}});
    require(repaired_trait.accepted && repaired_trait.snapshot.valid &&
                !repaired_trait.snapshot.dirty && !repaired_trait.diagnostics_removed.empty(),
            "Restoring a Trait clears dependent diagnostics without full Project reconstruction");

    require(project->inspect_record("variables/policy-entry-allowed").accepted &&
                project->inspect_record("rooms/room-lifecycle-start").accepted,
            "Referenced Variable and Room can be inspected without opening other record owners");
    const auto comparable =
        project->patch(4, {{RoomPatch::Operation::Add,
                            "/rooms/room-lifecycle-start/data/exits/1/condition/value", "true"}});
    require(comparable.accepted && comparable.snapshot.valid,
            "A typed comparison Value can be added without changing its referenced Variable");
    const auto changed_variable = project->patch(
        5,
        {{RoomPatch::Operation::Replace, "/variables/policy-entry-allowed/data/type", "\"string\""},
         {RoomPatch::Operation::Replace, "/variables/policy-entry-allowed/data/value",
          "\"available\""}});
    require(
        changed_variable.accepted && !changed_variable.snapshot.valid &&
            std::any_of(changed_variable.snapshot.diagnostics.begin(),
                        changed_variable.snapshot.diagnostics.end(),
                        [](const Diagnostic& item) {
                            return item.path ==
                                       "/rooms/room-lifecycle-start/data/exits/1/condition/value" &&
                                   item.code == "authoring.condition.variable-type-mismatch";
                        }),
        "Variable type edits invalidate dependent Room comparison Values");
    require(
        !project
             ->save_owners(6, {"variables/policy-entry-allowed"}, false,
                           TransactionDecision::KeepComments)
             .accepted,
        "Cannot Save a valid Variable whose newly incompatible type breaks an inspected condition");
    require(!project
                 ->save_owners(6, {"rooms/room-lifecycle-start"}, false,
                               TransactionDecision::KeepComments)
                 .accepted,
            "Cannot Save a structurally valid Room with an incompatible referenced Variable");
    const auto fixed_variable = project->patch(
        6,
        {{RoomPatch::Operation::Replace, "/variables/policy-entry-allowed/data/type",
          "\"boolean\""},
         {RoomPatch::Operation::Replace, "/variables/policy-entry-allowed/data/value", "false"}});
    require(fixed_variable.accepted && fixed_variable.snapshot.valid &&
                !fixed_variable.diagnostics_removed.empty(),
            "Dependent comparison diagnostics disappear when the referenced Variable is repaired");
    const auto removed_comparison =
        project->patch(7, {{RoomPatch::Operation::Remove,
                            "/rooms/room-lifecycle-start/data/exits/1/condition/value", ""}});
    require(
        removed_comparison.accepted && removed_comparison.snapshot.valid &&
            !removed_comparison.snapshot.dirty,
        "Restoring the optional comparison Value returns the entire working Project to baseline");

    const auto instance_override = project->patch(
        8, {{RoomPatch::Operation::Replace,
             "/interactableInstances/state-specimen-instance/localProperties/0/type", "\"enum\""},
            {RoomPatch::Operation::Add,
             "/interactableInstances/state-specimen-instance/localProperties/0/enumValues",
             R"(["instance-value"])"}});
    require(
        instance_override.accepted && !instance_override.snapshot.valid &&
            std::any_of(
                instance_override.snapshot.diagnostics.begin(),
                instance_override.snapshot.diagnostics.end(),
                [](const Diagnostic& item) {
                    return item.path ==
                               "/interactableInstances/state-specimen-instance/localProperties/0" &&
                           item.code == "authoring.interactable.instance_property_schema";
                }),
        "Valid local enum Value still diagnoses incompatibility with an inherited string Property");
    require(
        !project->save_owners(9, {"project"}, false, TransactionDecision::KeepComments).accepted,
        "Cannot publish an invalid Instance-local schema through the manifest Save");
    const auto fixed_override = project->patch(
        9,
        {{RoomPatch::Operation::Remove,
          "/interactableInstances/state-specimen-instance/localProperties/0/enumValues", ""},
         {RoomPatch::Operation::Replace,
          "/interactableInstances/state-specimen-instance/localProperties/0/type", "\"string\""}});
    require(fixed_override.accepted && fixed_override.snapshot.valid &&
                !fixed_override.snapshot.dirty,
            "Reverting an Instance override removes dependent errors and restores sparse source");

    const auto variable_source = temp.root / "records/variables/board-stock.yaml";
    const auto room_source = temp.root / "records/rooms/room-lifecycle-start.yaml";
    const auto untouched_room = read(room_source);
    const auto edited_variable = project->patch(
        10, {{RoomPatch::Operation::Replace, "/variables/board-stock/data/value", "7"}});
    require(edited_variable.accepted && edited_variable.snapshot.valid,
            "Valid typed Variable changes are dirty without affecting unrelated owners");
    const auto persisted = project->save_owners(11, {"variables/board-stock"}, false,
                                                TransactionDecision::KeepComments);
    require(persisted.accepted && read(room_source) == untouched_room &&
                read(variable_source).find("value: 7") != std::string::npos,
            "Source-aware Save publishes only the selected Variable YAML");
    auto reopened = ProjectSession::open(temp.root, error);
    require(reopened && reopened->inspect_record("variables/board-stock").accepted &&
                reopened->record_snapshots().at("variables/board-stock").normalized_json ==
                    project->record_snapshots().at("variables/board-stock").normalized_json,
            "Reopened Variable retains the saved typed effective Value");
}

void structural_record_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    const auto original_layout = temp.root / "records/layouts/notice-board";
    const auto removed_layout = temp.root / "records/layouts/structural-sidecar";
    const auto movable_layout = temp.root / "records/layouts/structural-movable";
    const auto renamed_layout = temp.root / "records/layouts/structural-renamed";
    std::filesystem::copy(original_layout, removed_layout,
                          std::filesystem::copy_options::recursive);
    std::filesystem::copy(original_layout, movable_layout,
                          std::filesystem::copy_options::recursive);
    auto layout_source = read(removed_layout / "layout.yaml");
    const auto layout_id = layout_source.find("id: notice-board");
    require(layout_id != std::string::npos, "Layout fixture must carry a source identity");
    layout_source.replace(layout_id, std::string("id: notice-board").size(),
                          "id: structural-sidecar");
    write(removed_layout / "layout.yaml", layout_source);
    auto movable_source = read(movable_layout / "layout.yaml");
    const auto movable_id = movable_source.find("id: notice-board");
    require(movable_id != std::string::npos, "Layout fixture has expected identity");
    movable_source.replace(movable_id, std::string("id: notice-board").size(),
                           "id: structural-movable");
    write(movable_layout / "layout.yaml", movable_source);
    const auto original_asset = temp.root / "assets/native-structural/clip.bin";
    std::filesystem::create_directories(original_asset.parent_path());
    const auto asset_bytes = std::string("\0asset\xff", 7);
    write(original_asset, asset_bytes);
    const auto old_file = temp.root / "records/variables/board-stock-copy.yaml";
    const auto new_file = temp.root / "records/variables/board-stock-renamed.yaml";
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Structural source Project opens with sidecar fixture");
    require(project->inspect_record("layouts/structural-sidecar").accepted,
            "Deleted Layout has a native source snapshot for undo");
    const auto deleted_layout_value =
        project->record_snapshots().at("layouts/structural-sidecar").source_json;
    const auto deleted_rml = read(removed_layout / "layout.rml");
    const auto remove_layout =
        project->patch(project->snapshot().working_revision,
                       {{RoomPatch::Operation::Remove, "/layouts/structural-sidecar", ""}});
    require(remove_layout.accepted, "Native Layout deletion stages its source and companions");
    write(removed_layout / "layout.rml", deleted_rml + "external edit");
    const auto concurrent_delete = project->save_owners(remove_layout.snapshot.working_revision,
                                                        {"layouts/structural-sidecar"}, false,
                                                        TransactionDecision::RemoveComments);
    require(!concurrent_delete.accepted && std::filesystem::exists(removed_layout / "layout.yaml"),
            "A changed companion after Delete staging rejects the whole native transaction");
    write(removed_layout / "layout.rml", deleted_rml);
    const auto deleted_layout = project->save_owners(remove_layout.snapshot.working_revision,
                                                     {"layouts/structural-sidecar"}, false,
                                                     TransactionDecision::RemoveComments);
    require(deleted_layout.accepted && !std::filesystem::exists(removed_layout / "layout.yaml") &&
                !std::filesystem::exists(removed_layout / "layout.rml") &&
                !std::filesystem::exists(removed_layout / "layout.rcss") &&
                !std::filesystem::exists(removed_layout / "layout.lua"),
            "A native Layout removal journals YAML and all local source companions together: " +
                deleted_layout.error);
    const auto archived_rml = temp.root / ".noveltea/trash/layouts/structural-sidecar/layout.rml";
    require(read(archived_rml) == deleted_rml,
            "Deleted Layout companions remain in journal-owned undo storage");
    // Simulate the worker restarting between a committed deletion and Undo.
    project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Committed Layout deletion reopens");
    const auto undo_layout = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Add, "/layouts/structural-sidecar", deleted_layout_value}}, {},
        {{"layouts/structural-sidecar", "layouts/structural-sidecar"}});
    require(undo_layout.accepted && undo_layout.snapshot.valid,
            "Layout undo stages archived companions after a native worker restart: " +
                undo_layout.error);
    write(archived_rml, deleted_rml + "external archive mutation");
    const auto undo_race =
        project->save_owners(undo_layout.snapshot.working_revision, {"layouts/structural-sidecar"},
                             false, TransactionDecision::KeepComments);
    require(!undo_race.accepted && !std::filesystem::exists(removed_layout / "layout.yaml"),
            "An altered archived companion rejects atomic Layout undo");
    write(archived_rml, deleted_rml);
    const auto undo_saved =
        project->save_owners(undo_layout.snapshot.working_revision, {"layouts/structural-sidecar"},
                             false, TransactionDecision::KeepComments);
    require(undo_saved.accepted && read(removed_layout / "layout.rml") == deleted_rml &&
                !std::filesystem::exists(archived_rml),
            "Layout undo atomically restores YAML and companions and consumes the tombstone: " +
                undo_saved.error);
    require(project->inspect_record("layouts/structural-movable").accepted,
            "Layout with source companions can be inspected before structural rename");
    const auto moved_bytes = read(movable_layout / "layout.rml");
    auto moving =
        Json::parse(project->record_snapshots().at("layouts/structural-movable").source_json);
    moving.at("id") = "structural-renamed";
    const auto rename_layout = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Remove, "/layouts/structural-movable", ""},
         {RoomPatch::Operation::Add, "/layouts/structural-renamed", moving.to_string()}},
        {}, {{"layouts/structural-renamed", "layouts/structural-movable"}});
    require(rename_layout.accepted && rename_layout.snapshot.valid &&
                !std::filesystem::exists(renamed_layout),
            "Native Layout rename stages complete valid source without prematurely moving files: " +
                rename_layout.error);
    write(movable_layout / "layout.rml", "<div>concurrent external Layout edit</div>");
    const auto raced_layout =
        project->save_owners(rename_layout.snapshot.working_revision,
                             {"layouts/structural-movable", "layouts/structural-renamed"}, false,
                             TransactionDecision::RemoveComments);
    require(!raced_layout.accepted && !std::filesystem::exists(renamed_layout) &&
                read(movable_layout / "layout.rml") != moved_bytes,
            "Concurrent Layout companion modification prevents partial native rename");
    write(movable_layout / "layout.rml", moved_bytes);
    const auto moved =
        project->save_owners(rename_layout.snapshot.working_revision,
                             {"layouts/structural-movable", "layouts/structural-renamed"}, false,
                             TransactionDecision::RemoveComments);
    require(moved.accepted && !std::filesystem::exists(movable_layout / "layout.yaml") &&
                !std::filesystem::exists(movable_layout / "layout.rml") &&
                read(renamed_layout / "layout.rml") == moved_bytes &&
                std::filesystem::exists(renamed_layout / "layout.yaml"),
            "Native Layout identity change atomically journals the metadata and companions: " +
                moved.error);
    auto undo_moving = moving;
    undo_moving.at("id") = "structural-movable";
    const auto reverse = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Remove, "/layouts/structural-renamed", ""},
         {RoomPatch::Operation::Add, "/layouts/structural-movable", undo_moving.to_string()}},
        {}, {{"layouts/structural-movable", "layouts/structural-renamed"}});
    require(reverse.accepted, "Native Layout rename Undo stages the archived destination");
    const auto reversed =
        project->save_owners(reverse.snapshot.working_revision,
                             {"layouts/structural-renamed", "layouts/structural-movable"}, false,
                             TransactionDecision::RemoveComments);
    require(reversed.accepted && read(movable_layout / "layout.rml") == moved_bytes &&
                !std::filesystem::exists(temp.root /
                                         ".noveltea/trash/layouts/structural-movable/layout.rml"),
            "Native rename Undo consumes prior destination archive atomically: " + reversed.error);
    const auto forward_again = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Remove, "/layouts/structural-movable", ""},
         {RoomPatch::Operation::Add, "/layouts/structural-renamed", moving.to_string()}},
        {}, {{"layouts/structural-renamed", "layouts/structural-movable"}});
    require(forward_again.accepted, "Native Layout rename Redo stages its own archive");
    const auto redone =
        project->save_owners(forward_again.snapshot.working_revision,
                             {"layouts/structural-movable", "layouts/structural-renamed"}, false,
                             TransactionDecision::RemoveComments);
    require(redone.accepted && read(renamed_layout / "layout.rml") == moved_bytes &&
                !std::filesystem::exists(temp.root /
                                         ".noveltea/trash/layouts/structural-renamed/layout.rml"),
            "Native rename Undo/Redo consumes archives without an occupied-path collision: " +
                redone.error);
    const auto duplicate_layout = temp.root / "records/layouts/structural-duplicate";
    auto duplicate =
        Json::parse(project->record_snapshots().at("layouts/structural-renamed").source_json);
    duplicate.at("id") = "structural-duplicate";
    duplicate.at("label") = "Copied structural Layout";
    const auto duplicated = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Add, "/layouts/structural-duplicate", duplicate.to_string()}}, {},
        {{"layouts/structural-duplicate", "layouts/structural-renamed"}});
    require(duplicated.accepted && duplicated.snapshot.valid &&
                !std::filesystem::exists(duplicate_layout / "layout.rml"),
            "Explicit generic Layout copy source resolves ambiguous matching physical owners: " +
                duplicated.error);
    const auto duplicate_saved =
        project->save_owners(duplicated.snapshot.working_revision, {"layouts/structural-duplicate"},
                             false, TransactionDecision::KeepComments);
    require(duplicate_saved.accepted &&
                read(duplicate_layout / "layout.rml") == read(renamed_layout / "layout.rml") &&
                std::filesystem::exists(renamed_layout / "layout.rml"),
            "Generic structural duplicate journals copied Layout companions without deleting "
            "the original: " +
                duplicate_saved.error);
    require(project && project->inspect_record("variables/board-stock").accepted,
            "Existing record must be inspectable before structural patch");
    auto copied = Json::parse(project->record_snapshots().at("variables/board-stock").source_json);
    copied.at("id") = "board-stock-copy";
    const auto seeded = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Add, "/variables/board-stock-copy", copied.to_string()}});
    require(seeded.accepted && seeded.snapshot.valid && !std::filesystem::exists(old_file),
            "New record and native Asset transition are staged before journaled Save");
    ProjectAssetTransition trash;
    trash.paths = {"assets/native-structural/clip.bin"};
    std::filesystem::remove(original_asset);
    const auto asset_conflict =
        project->save_owners(seeded.snapshot.working_revision, {"variables/board-stock-copy"},
                             false, TransactionDecision::KeepComments, {}, {}, trash);
    require(!asset_conflict.accepted && !std::filesystem::exists(old_file) &&
                !std::filesystem::exists(original_asset),
            "Missing Asset source prevents partial YAML structural Save");
    write(original_asset, asset_bytes);
    const auto asset_saved =
        project->save_owners(seeded.snapshot.working_revision, {"variables/board-stock-copy"},
                             false, TransactionDecision::KeepComments, {}, {}, trash);
    require(asset_saved.accepted && asset_saved.asset_trash_moves.size() == 1 &&
                std::filesystem::exists(old_file) && !std::filesystem::exists(original_asset),
            "Native journal creates YAML and trashes original binary asset atomically: " +
                asset_saved.error);
    const auto trash_path = temp.root / asset_saved.asset_trash_moves.front().second;
    require(read(trash_path) == asset_bytes,
            "Binary trash preserves byte-exact content including embedded NUL");
    ProjectAssetTransition restore;
    restore.kind = ProjectAssetTransition::Kind::Restore;
    restore.moves = asset_saved.asset_trash_moves;
    write(original_asset, "occupied");
    const auto restore_conflict =
        project->save_owners(asset_saved.snapshot.working_revision, {}, false,
                             TransactionDecision::KeepComments, {}, {}, restore);
    require(!restore_conflict.accepted && read(original_asset) == "occupied" &&
                read(trash_path) == asset_bytes,
            "Native Asset restore refuses occupied destination without touching trash");
    std::filesystem::remove(original_asset);
    const auto restored_asset =
        project->save_owners(asset_saved.snapshot.working_revision, {}, false,
                             TransactionDecision::KeepComments, {}, {}, restore);
    require(restored_asset.accepted && read(original_asset) == asset_bytes &&
                !std::filesystem::exists(trash_path),
            "Native Asset restore commits exact binary and trash deletion together: " +
                restored_asset.error);
    const auto import_stage =
        temp.root / ".noveltea/native-asset-import/123e4567-e89b-12d3-a456-426614174000";
    const auto imported_asset = temp.root / "assets/native-structural/published.bin";
    std::filesystem::create_directories(import_stage.parent_path());
    write(import_stage, asset_bytes);
    ProjectAssetTransition publication;
    publication.kind = ProjectAssetTransition::Kind::Publish;
    publication.publications.push_back(
        {"assets/native-structural/published.bin",
         ".noveltea/native-asset-import/123e4567-e89b-12d3-a456-426614174000",
         noveltea::core::xxh3_128_revision(asset_bytes)});
    auto wrong_revision = publication;
    wrong_revision.publications[0].source_revision = "sha256:invalid";
    const auto rejected_publication =
        project->save_owners(restored_asset.snapshot.working_revision, {}, false,
                             TransactionDecision::KeepComments, {}, {}, wrong_revision);
    require(!rejected_publication.accepted && std::filesystem::exists(import_stage) &&
                !std::filesystem::exists(imported_asset),
            "Stale staged Asset bytes reject publication without any partial write");
    const auto published =
        project->save_owners(restored_asset.snapshot.working_revision, {}, false,
                             TransactionDecision::KeepComments, {}, {}, publication);
    require(published.accepted && read(imported_asset) == asset_bytes &&
                !std::filesystem::exists(import_stage),
            "Native Asset publication moves immutable staged bytes in one transaction: " +
                published.error);
    write(import_stage, asset_bytes);
    const auto occupied =
        project->save_owners(published.snapshot.working_revision, {}, false,
                             TransactionDecision::KeepComments, {}, {}, publication);
    require(!occupied.accepted && read(imported_asset) == asset_bytes &&
                read(import_stage) == asset_bytes,
            "Native Asset publication refuses occupied destinations");
    ProjectAssetTransition organization;
    organization.kind = ProjectAssetTransition::Kind::Move;
    organization.moves.emplace_back("assets/native-structural/published.bin",
                                    "support/published.bin");
    const auto organized =
        project->save_owners(published.snapshot.working_revision, {}, false,
                             TransactionDecision::KeepComments, {}, {}, organization);
    require(organized.accepted && !std::filesystem::exists(imported_asset) &&
                read(temp.root / "support/published.bin") == asset_bytes,
            "Native Asset organization journals byte-exact moves into Support: " + organized.error);
    const auto native_script = temp.root / "scripts/native-file-511.lua";
    const auto native_moved_script = temp.root / "scripts/native-file-511-moved.lua";
    ProjectAssetTransition source_create;
    source_create.kind = ProjectAssetTransition::Kind::SourceFiles;
    source_create.source_files.push_back({"scripts/native-file-511.lua", "absent", "return 511\n"});
    const auto source_created =
        project->save_owners(organized.snapshot.working_revision, {}, false,
                             TransactionDecision::KeepComments, {}, {}, source_create);
    require(source_created.accepted && read(native_script) == "return 511\n",
            "Native source-file creation commits through native journal: " + source_created.error);
    const auto colliding_source =
        project->save_owners(source_created.snapshot.working_revision, {}, false,
                             TransactionDecision::KeepComments, {}, {}, source_create);
    require(!colliding_source.accepted && read(native_script) == "return 511\n",
            "Native source-file collision refuses overwrite");
    ProjectAssetTransition source_move;
    source_move.kind = ProjectAssetTransition::Kind::SourceFiles;
    source_move.source_files.push_back({"scripts/native-file-511.lua",
                                        noveltea::core::xxh3_128_revision("return 511\n"),
                                        std::nullopt});
    source_move.source_files.push_back(
        {"scripts/native-file-511-moved.lua", "absent", "return 511\n"});
    const auto source_moved =
        project->save_owners(source_created.snapshot.working_revision, {}, false,
                             TransactionDecision::KeepComments, {}, {}, source_move);
    require(source_moved.accepted && !std::filesystem::exists(native_script) &&
                read(native_moved_script) == "return 511\n",
            "Native source-file rename atomically publishes destination and removes source: " +
                source_moved.error);
    auto invalid_move = source_move;
    invalid_move.source_files[0].path = "scripts/native-file-511-moved.lua";
    invalid_move.source_files[0].expected_revision = "sha256:stale";
    invalid_move.source_files[1].path = "scripts/native-file-511.lua";
    const auto rejected_source =
        project->save_owners(source_moved.snapshot.working_revision, {}, false,
                             TransactionDecision::KeepComments, {}, {}, invalid_move);
    require(!rejected_source.accepted && read(native_moved_script) == "return 511\n" &&
                !std::filesystem::exists(native_script),
            "Native source-file transaction rejects stale source revision atomically");
    const auto folder_created = project->mutate_source_directory(
        source_moved.snapshot.working_revision, "create", "scripts/native-empty-511", "");
    require(folder_created.accepted,
            "Native empty source folder creation: " + folder_created.error);
    const auto folder_moved = project->mutate_source_directory(
        folder_created.snapshot.working_revision, "move", "scripts/native-empty-511",
        "scripts/native-empty-511-moved");
    require(folder_moved.accepted, "Native empty folder relocation: " + folder_moved.error);
    const auto folder_deleted = project->mutate_source_directory(
        folder_moved.snapshot.working_revision, "delete", "scripts/native-empty-511-moved", "");
    require(folder_deleted.accepted &&
                !std::filesystem::exists(temp.root / "scripts/native-empty-511-moved"),
            "Native empty folder deletion: " + folder_deleted.error);
    require(project->inspect_record("assets/counter-document").accepted,
            "Native Asset source template must be admitted");
    auto imported_record =
        Json::parse(project->record_snapshots().at("assets/counter-document").source_json);
    imported_record.at("id") = "native-published-asset";
    imported_record.at("label") = "Native published binary";
    imported_record.at("data").at("kind") = "binary";
    imported_record.at("data").at("source").at("path") =
        "assets/native-structural/published-record.bin";
    imported_record.at("data").at("mimeType") = "application/octet-stream";
    imported_record.at("data").at("extension") = ".bin";
    const auto candidate_record =
        project->patch(folder_deleted.snapshot.working_revision,
                       {{RoomPatch::Operation::Add, "/assets/native-published-asset",
                         imported_record.to_string()}});
    require(candidate_record.accepted,
            "A new Asset record may be staged while its binary is not yet published");
    const auto imported_staging =
        temp.root / ".noveltea/native-asset-import/123e4567-e89b-12d3-a456-426614174001";
    write(imported_staging, asset_bytes);
    ProjectAssetTransition imported_publication;
    imported_publication.kind = ProjectAssetTransition::Kind::Publish;
    imported_publication.publications.push_back(
        {"assets/native-structural/published-record.bin",
         ".noveltea/native-asset-import/123e4567-e89b-12d3-a456-426614174001",
         exact_source_revision(asset_bytes)});
    const auto imported_record_file = temp.root / "records/assets/native-published-asset.yaml";
    const auto import_accepted = project->save_owners(
        candidate_record.snapshot.working_revision, {"assets/native-published-asset"}, false,
        TransactionDecision::KeepComments, {}, {}, imported_publication);
    require(import_accepted.accepted && std::filesystem::exists(imported_record_file) &&
                read(temp.root / "assets/native-structural/published-record.bin") == asset_bytes,
            "Native Asset record and binary publication commit atomically: " +
                import_accepted.error);
    const auto observes_asset_source = [&](const std::string& path) {
        const auto observed = project->observe_sources();
        const auto revisions = project->verified_source_revisions();
        return !observed.delta_revisions.contains(path) && revisions && revisions->contains(path) &&
               revisions->at(path) != "absent";
    };
    require(observes_asset_source("assets/native-structural/published-record.bin"),
            "The editor's own Asset import must observe its file without reporting it as changed");
    write(temp.root / "assets/native-structural/relinked-record.bin", asset_bytes);
    const auto relinked = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Replace, "/assets/native-published-asset/data/source/path",
          "\"assets/native-structural/relinked-record.bin\""}});
    require(relinked.accepted, "Native Asset relink: " + relinked.error);
    const auto relink_saved =
        project->save_owners(relinked.snapshot.working_revision, {"assets/native-published-asset"},
                             false, TransactionDecision::KeepComments);
    require(relink_saved.accepted && project->observe_sources().delta_revisions.contains(
                                         "assets/native-structural/relinked-record.bin"),
            "The editor's own Asset relink must observe the new file: " + relink_saved.error);
    const auto source = read(old_file);
    copied.at("id") = "board-stock-renamed";
    const auto structural = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Remove, "/variables/board-stock-copy", ""},
         {RoomPatch::Operation::Add, "/variables/board-stock-renamed", copied.to_string()}});
    require(structural.accepted && structural.snapshot.dirty &&
                structural.affected_records ==
                    std::vector<std::string>(
                        {"variables/board-stock-copy", "variables/board-stock-renamed"}) &&
                !project->record_snapshots().contains("variables/board-stock-copy") &&
                project->record_snapshots().contains("variables/board-stock-renamed") &&
                read(old_file) == source && !std::filesystem::exists(new_file),
            "A native structural rename stages removal and creation without writing disk");
    const auto canceled =
        project->save_owners(structural.snapshot.working_revision,
                             {"variables/board-stock-copy", "variables/board-stock-renamed"}, false,
                             TransactionDecision::Cancel);
    require(!canceled.accepted && read(old_file) == source && !std::filesystem::exists(new_file),
            "Canceled structural Save has no physical effects");
    const auto saved =
        project->save_owners(structural.snapshot.working_revision,
                             {"variables/board-stock-copy", "variables/board-stock-renamed"}, false,
                             TransactionDecision::RemoveComments);
    require(
        saved.accepted && !std::filesystem::exists(old_file) && std::filesystem::exists(new_file) &&
            saved.affected_records == std::vector<std::string>({"variables/board-stock-copy",
                                                                "variables/board-stock-renamed"}),
        "Native journal atomically commits a record deletion and a record creation: " +
            saved.error + " owners=" + Json(saved.affected_records).to_string() +
            " oldExists=" + std::to_string(std::filesystem::exists(old_file)) +
            " newExists=" + std::to_string(std::filesystem::exists(new_file)));
    auto reopened = ProjectSession::open(temp.root, error);
    require(reopened && !reopened->inspect_record("variables/board-stock-copy").accepted &&
                reopened->inspect_record("variables/board-stock-renamed").accepted,
            "Structural record changes survive reopening without ghost sources");

    const auto restored = project->patch(
        saved.snapshot.working_revision,
        {{RoomPatch::Operation::Remove, "/variables/board-stock-renamed", ""},
         {RoomPatch::Operation::Add, "/variables/board-stock-copy",
          Json::parse(project->record_snapshots().at("variables/board-stock-renamed").source_json)
              .to_string()}});
    // The final add above deliberately uses the wrong identity; the native
    // record schema must refuse this before Save, with zero working changes.
    require(!restored.accepted && std::filesystem::exists(new_file) &&
                !std::filesystem::exists(old_file),
            "A malformed reverse structural patch does not partially mutate the session");

    auto next =
        Json::parse(project->record_snapshots().at("variables/board-stock-renamed").source_json);
    next.at("id") = "board-stock-final";
    const auto pending = project->patch(
        saved.snapshot.working_revision,
        {{RoomPatch::Operation::Remove, "/variables/board-stock-renamed", ""},
         {RoomPatch::Operation::Add, "/variables/board-stock-final", next.to_string()}});
    require(pending.accepted, "A second multi-source native rename stages successfully");
    const auto final_file = temp.root / "records/variables/board-stock-final.yaml";
    const auto committed_source = read(new_file);
    write(new_file, committed_source + "# concurrent comment\n");
    const auto stale =
        project->save_owners(pending.snapshot.working_revision,
                             {"variables/board-stock-renamed", "variables/board-stock-final"},
                             false, TransactionDecision::RemoveComments);
    require(!stale.accepted && read(new_file) == committed_source + "# concurrent comment\n" &&
                !std::filesystem::exists(final_file),
            "A stale deletion CAS rejects the entire multi-file structural Save");
}

void source_analysis_roundtrip(const std::filesystem::path& fixture)
{
    const auto profile = analyze_project_text("scripts/progression.lua", R"lua(
-- Game.profile.unlock('comment')
local fake = "Game.profile.get('string')"
Game.profile.unlock('ending')
noveltea.profile.is_unlocked('missing')
Game.profile.get('count')
Game.profile.set('count', 4)
Game.profile.set('count', 'bad')
Game.profile.set('count', 0.5)
Game.profile.set('data', {items={'first', Data.null}})
Game.profile.set('data', {items={}})
Game.profile.set('data', {items={false}})
Game.profile.set('data', {other={}})
Game.profile.set('data', {items=dynamic})
Game.profile.clear('not-' .. suffix)
other.Game.profile.get('not-api')
Game.profile.get(dynamic_id)
)lua");
    require(profile.complete && profile.profile_references.size() == 11,
            "Profile analysis distinguishes direct closed literal IDs from computed calls");
    const auto profile_manifest = R"json({
        "unlocks":{"ending":{"kind":"ending"}},
        "profileProperties":{
            "count":{"type":"integer","nullable":false,"defaultValue":0},
            "data":{"type":"object","nullable":false,"fields":{
                "items":{"required":true,"shape":{"type":"array","nullable":false,
                    "items":{"type":"string","nullable":true}}}},"defaultValue":{"items":[]}}
        }
    })json";
    const auto profile_issues = validate_profile_lua_references(profile_manifest, profile);
    require(profile_issues.size() == 5 &&
                profile_issues[0].code == "authoring.profile.lua_unknown_id" &&
                std::all_of(profile_issues.begin() + 1, profile_issues.end(),
                            [](const auto& issue) {
                                return issue.code == "authoring.profile.lua_literal_type" &&
                                       issue.line.has_value() && issue.column.has_value();
                            }),
            "Profile literal validation rejects unknown IDs and recursive State Shape mismatches");
    const auto profile_layout = analyze_project_text(
        "layouts/probe.rml",
        "<rml><head><script>Game.profile.get('missing')</script></head>"
        "<body onclick=\"noveltea.profile.set('count', false)\"></body></rml>");
    require(validate_profile_lua_references(profile_manifest, profile_layout).size() == 2,
            "Profile literal certification covers RML script blocks and event attributes");
    const auto controller = analyze_project_text("scripts/controller.lua", R"lua(
-- ctx:spawn_sprite({asset = "comment"})
local a = import("helper")
local b = import("not-" .. variable)
ctx:spawn_sprite({asset = "sprite", animation = "idle", material = "mat",
                  ignored = {asset = "nested"}})
ctx:spawn_mesh({primitive = "box"})
ctx:spawn_mesh({primitive = "plane", texture = "mesh-texture", material = "mat"})
ctx:spawn_text({style = "caption", material = "font-mat"})
ctx:spawn_composition({composition = "widget"})
ctx:spawn_model({asset = "door", textureOverrides = {albedo = {baseColor = "door-image"},
    ["metal-surface"] = {metallicRoughness = "metal-image"}, ignored = choose("not-a-literal"),
    nested = {asset = "not-a-texture"}}})
ctx:spawn_model({asset = dynamic_model, textureOverrides = overrides})
ctx:spawn_model({asset = "door", materialOverrides = {paint = {material = "toon",
    textureOverrides = {baseColor = "toon-paint"}, textures = {s_detail = {source = "detail-image"}}}}})
ctx:play_sfx("sound", {})
ctx:play_sfx({asset = "voice"})
ctx.cursor:set_image("cursor")
ctx.input:is_action_down("move_left")
ctx.input:is_action_down("move_" .. variable)
node:set_material("override")
ctx:spawn_sprite({asset = "dynamic" .. variable})
other.ctx:spawn_sprite({asset = "not-ctx"})
local ignored = 'ctx:spawn_sprite({asset = "string"})'
)lua",
                                                 true);
    std::set<std::pair<std::string, std::string>> inferred;
    for (const auto& reference : controller.controller_references)
        inferred.emplace(reference.family, reference.id);
    require(controller.complete && controller.controller_requires_spatial_3d &&
                inferred ==
                    std::set<std::pair<std::string, std::string>>{{"scripts", "helper"},
                                                                  {"images", "sprite"},
                                                                  {"animations", "idle"},
                                                                  {"materials", "mat"},
                                                                  {"images", "mesh-texture"},
                                                                  {"textStyles", "caption"},
                                                                  {"materials", "font-mat"},
                                                                  {"compositions", "widget"},
                                                                  {"models", "door"},
                                                                  {"images", "door-image"},
                                                                  {"images", "metal-image"},
                                                                  {"materials", "toon"},
                                                                  {"images", "toon-paint"},
                                                                  {"images", "detail-image"},
                                                                  {"audio", "sound"},
                                                                  {"audio", "voice"},
                                                                  {"images", "cursor"},
                                                                  {"inputActions", "move_left"},
                                                                  {"materials", "override"}},
            "Controller dependency inference recognizes only closed direct literal positions");
    const auto stage_mounts =
        analyze_project_text("scripts/stages.lua",
                             "-- noveltea.stages.mount('slot', 'ignored')\n"
                             "noveltea.stages.mount('slot', 'compass', {owner='session'})\n"
                             "noveltea.stages.mount(slot_for('corner', 1), 'map')\n"
                             "noveltea.stages.mount('slot', 'com' .. 'puted')\n"
                             "other.noveltea.stages.mount('slot', 'not-api')\n",
                             true);
    require(stage_mounts.complete && stage_mounts.recognized_references.size() == 2 &&
                stage_mounts.recognized_references[0].collection == "stages" &&
                stage_mounts.recognized_references[0].id == "compass" &&
                stage_mounts.recognized_references[0].recognized_by == "noveltea.stages.mount" &&
                stage_mounts.recognized_references[1].id == "map",
            "Stage mount analysis recognizes only direct literal second arguments");
    const auto lua = analyze_project_text("scripts/probe.lua",
                                          "-- Text.tr('ignored')\nlocal message = "
                                          "Text.tr('Hello'); local named = Text.msg([[notice]])\n");
    require(lua.complete && lua.diagnostics.empty() && lua.messages.size() == 2 &&
                lua.messages[0].kind == "local" && lua.messages[0].source == "Hello" &&
                lua.messages[0].line == 2 && lua.messages[1].kind == "named" &&
                lua.messages[1].source == "notice",
            "Native Lua analysis tracks direct managed literals with physical source locations");
    const auto invalid = analyze_project_text("scripts/probe.lua", "Text.tr(variable)\n");
    require(invalid.diagnostics.size() == 1 &&
                invalid.diagnostics[0].code == "authoring.localization.lua_source_literal" &&
                invalid.diagnostics[0].line == 1 &&
                invalid.diagnostics[0].source_path == "scripts/probe.lua",
            "Unsupported managed Lua calls carry existing diagnostic codes and file provenance");
    const auto markup = analyze_project_text(
        "records/layouts/probe/layout.rml",
        "<body><button onclick=\"Text.tr('Click')\">OK</button>"
        "<script>Text.tr('Inline')</script><script src=\"scripts/menu.lua\" /></body>");
    require(markup.complete && markup.messages.size() == 2 &&
                markup.messages[0].source == "Click" && markup.messages[1].source == "Inline" &&
                markup.references.size() == 1 && markup.references[0].kind == "script" &&
                markup.references[0].target == "scripts/menu.lua",
            "RML event handlers, embedded Lua and external dependencies share source analysis");
    const auto linked = analyze_project_text(
        "assets/ui/probe.rml",
        "<rml><head><link type=\"text/rcss\" href=\"project:/assets/ui/shared.rcss\"/>"
        "<link type=\"text/template\" href=\"project:/assets/ui/counter-template.rml\"/>"
        "</head><body><script src=\"project:/scripts/layout-counter-ui.lua\"/></body></rml>");
    require(linked.complete && linked.references.size() == 3 &&
                linked.references[0].kind == "stylesheet" &&
                linked.references[0].target == "project:/assets/ui/shared.rcss" &&
                linked.references[1].kind == "template-link" &&
                linked.references[2].kind == "script",
            "Native RML analysis recognizes stylesheet, template and script resource purposes");
    const auto inline_messages = analyze_project_text(
        "records/layouts/probe/layout.rml", "<rml><body><nt-tr>Source <b>markup</b></nt-tr>"
                                            "<nt-tr key=\"lab.read\" /></body></rml>");
    require(inline_messages.complete && inline_messages.messages.size() == 2 &&
                inline_messages.messages[0].kind == "local" &&
                inline_messages.messages[0].source == "Source <b>markup</b>" &&
                inline_messages.messages[1].kind == "named" &&
                inline_messages.messages[1].source == "lab.read",
            "Native RML extraction retains local and named nt-tr occurrences");
    const auto stylesheet =
        analyze_project_text("records/layouts/probe/layout.rcss",
                             "/* cursor: ignored */\nbutton { cursor: hand !important; }\n"
                             "span { cursor: inspect; }\n");
    require(stylesheet.complete && stylesheet.cursors.size() == 2 &&
                stylesheet.cursors[0].name == "hand" && stylesheet.cursors[0].line == 2 &&
                stylesheet.cursors[1].name == "inspect",
            "RCSS source tracks cursor dependencies without matching comments");
    const auto styled =
        analyze_project_text("records/layouts/probe/layout.rml",
                             "<rml><head><style>button { cursor: hand; }</style></head>"
                             "<body style=\"cursor: inspect;\" /></rml>");
    require(styled.cursors.size() == 2 && styled.cursors[0].name == "hand" &&
                styled.cursors[1].name == "inspect",
            "RML style elements and style attributes expose cursor occurrences");
    const auto selectors = analyze_project_text(
        "scripts/probe.lua",
        "Text.plural(n, { one = 'One', other = '' })\n"
        "Text.select(kind, { ['other'] = 'Fallback' }, { context = 'Notice' })\n"
        "Text.tr('Hello', nil, { note = 'Reminder' })\n");
    require(selectors.complete && selectors.diagnostics.empty() && selectors.messages.size() == 3 &&
                selectors.messages[0].kind == "plural" && selectors.messages[0].source.empty() &&
                selectors.messages[1].kind == "select" &&
                selectors.messages[1].source == "Fallback",
            "Static managed plural/select cases accept empty source and quoted keys");
    const auto invalid_cases = analyze_project_text(
        "scripts/probe.lua", "Text.plural(n, { weird = 'Unsupported', other = 'Fallback' })\n"
                             "Text.select(n, { other = dynamic })\n"
                             "Text.tr('Hello', nil, { note = dynamic })\n");
    require(invalid_cases.diagnostics.size() == 3 &&
                invalid_cases.diagnostics[0].code ==
                    "authoring.localization.lua_plural_case_invalid" &&
                invalid_cases.diagnostics[1].code == "authoring.localization.lua_cases_static" &&
                invalid_cases.diagnostics[2].code == "authoring.localization.lua_metadata_static",
            "Invalid managed cases and dynamic metadata keep the TypeScript diagnostic codes");
    const auto escaped =
        analyze_project_text("scripts/probe.lua", "Text.msg(\"\\x67reeting\")\nText.tr(\"\\117\")\n"
                                                  "Text.tr(\"\\u{1F600}\")\n");
    require(escaped.complete && escaped.diagnostics.empty() && escaped.messages.size() == 3 &&
                escaped.messages[0].source == "greeting" && escaped.messages[1].source == "u" &&
                escaped.messages[2].source == "\xf0\x9f\x98\x80",
            "Lua hex, decimal and Unicode escapes match the runtime and TypeScript analyzer");
    const auto latin1 =
        analyze_project_text("scripts/probe.lua", R"(Text.tr("\233"); Text.tr("\xE9"))");
    require(latin1.complete && latin1.diagnostics.empty() && latin1.messages.size() == 2 &&
                latin1.messages[0].source == "\xc3\xa9" && latin1.messages[1].source == "\xc3\xa9",
            "Lua decimal and hexadecimal escapes produce Unicode scalar U+00E9 encoded as UTF-8");
    const auto unrecognized = analyze_project_text("scripts/probe.lua", "Text.tr(\"\\q\")");
    require(!unrecognized.complete && !unrecognized.diagnostics.empty(),
            "Unknown Lua escapes mark source analysis incomplete");
    const auto preserved = analyze_project_text(
        "scripts/probe.lua", "Text.select(mode, { sealed = 'Closed', other = 'Open' }, { context = "
                             "'Door', note = 'For translators' })\n"
                             "Text.tr('Hello {name}', { name = user }, { note = 'Name' })\n");
    require(preserved.complete && preserved.diagnostics.empty() && preserved.messages.size() == 2 &&
                preserved.messages[0].cases.size() == 2 &&
                preserved.messages[0].cases.at("sealed") == "Closed" &&
                preserved.messages[0].context == "Door" &&
                preserved.messages[0].translator_note == "For translators" &&
                preserved.messages[1].runtime_argument_names &&
                *preserved.messages[1].runtime_argument_names == std::vector<std::string>{"name"} &&
                preserved.messages[1].translator_note == "Name",
            "Managed occurrences preserve selector branches, guidance and runtime arguments");
    const auto missing_args =
        analyze_project_text("scripts/probe.lua", "Text.tr('Hello {name}')\n");
    require(missing_args.diagnostics.size() == 1 &&
                missing_args.diagnostics[0].code ==
                    "authoring.localization.lua_message_arguments_missing",
            "Missing managed runtime arguments fail native validation");

    TemporaryProject temp(fixture);
    std::string error;
    auto editor = ProjectSession::open(temp.root, error);
    require(editor != nullptr, "Cannot admit native source-analysis fixture: " + error);
    const auto path = std::string("scripts/notice-board.lua");
    const auto disk = read(temp.root / path);
    const auto clean = editor->snapshot();
    const auto baseline = editor->source_analyses();
    require(baseline.contains(path), "Saved Lua Project source must be analyzed natively");
    const auto unrelated = std::string("scripts/feature-lab-bootstrap.lua");
    require(baseline.contains(unrelated), "Independent Project source must be indexed");
    const auto staged = editor->stage_text_source(clean.working_revision, path,
                                                  "local message = Text.tr(variable)\n"
                                                  "Game.profile.unlock('undeclared-unlock')\n");
    require(staged.accepted && staged.snapshot.dirty && !staged.snapshot.valid &&
                !staged.diagnostics_added.empty() &&
                staged.diagnostics_added.front().source_path == path,
            "Dirty source must update the working validation without writing physical bytes");
    require(std::any_of(staged.snapshot.diagnostics.begin(), staged.snapshot.diagnostics.end(),
                        [&](const Diagnostic& issue) {
                            return issue.code == "authoring.profile.lua_unknown_id" &&
                                   issue.source_path == path && issue.line == 2;
                        }),
            "Working source validation reports literal profile IDs at physical source locations");
    require(read(temp.root / path) == disk,
            "Dirty source validation must not write to the Project Workspace");
    const auto changed = editor->source_analyses();
    require(changed.at(path).source_revision != baseline.at(path).source_revision &&
                changed.at(unrelated).source_revision == baseline.at(unrelated).source_revision,
            "One dirty source preserves unaffected analysis and dependency contributions");
    auto cli = ProjectSession::open(temp.root, error);
    require(cli && cli->snapshot().valid &&
                cli->source_analyses().at(path).source_revision ==
                    baseline.at(path).source_revision,
            "Separate CLI Project admission reads only saved physical source");
    require(!editor->stage_text_source(clean.working_revision, path, disk).accepted,
            "Stale source revisions cannot overwrite newer working text");
    require(!editor
                 ->stage_text_source(staged.snapshot.working_revision,
                                     "../scripts/notice-board.lua", "Text.tr('X')")
                 .accepted,
            "Text overlays cannot escape canonical Project paths");
    const auto reverted = editor->stage_text_source(staged.snapshot.working_revision, path, disk);
    require(reverted.accepted && reverted.snapshot.valid && !reverted.snapshot.dirty &&
                editor->text_source_overlays().empty() &&
                editor->source_analyses().at(path).source_revision ==
                    baseline.at(path).source_revision,
            "Reverting dirty Lua clears diagnostics without changing disk authority");

    const auto layout_path = std::string("records/layouts/notice-board/layout.rml");
    const auto layout_source = read(temp.root / layout_path);
    const auto staged_layout = editor->stage_text_source(
        reverted.snapshot.working_revision, layout_path,
        "<rml><body><button onclick=\"Text.msg('absent.message')\">Review</button>"
        "<script src=\"project:/scripts/not-declared.lua\" /></body></rml>");
    require(staged_layout.accepted && !staged_layout.snapshot.valid &&
                std::any_of(staged_layout.snapshot.diagnostics.begin(),
                            staged_layout.snapshot.diagnostics.end(),
                            [&](const Diagnostic& issue) {
                                return issue.code ==
                                           "authoring.localization.lua_named_message_missing" &&
                                       issue.path == "/layouts/notice-board/data/rml/sourceText" &&
                                       issue.source_path == layout_path && issue.line == 1;
                            }) &&
                std::any_of(staged_layout.snapshot.diagnostics.begin(),
                            staged_layout.snapshot.diagnostics.end(),
                            [&](const Diagnostic& issue) {
                                return issue.code == "authoring.lua.external_source_unresolved" &&
                                       issue.severity == "warning" &&
                                       issue.source_path == layout_path;
                            }),
            "Dirty RML produces consuming-owner diagnostics for managed Messages and undeclared "
            "dependencies");
    require(read(temp.root / layout_path) == layout_source,
            "A dirty Layout buffer is analyzed without writing its physical companion");
    const auto restored_layout = editor->stage_text_source(staged_layout.snapshot.working_revision,
                                                           layout_path, layout_source);
    require(restored_layout.accepted && restored_layout.snapshot.valid &&
                !restored_layout.snapshot.dirty,
            "RML source restoration also clears dependent diagnostics");
    const auto missing_stylesheet = editor->stage_text_source(
        restored_layout.snapshot.working_revision, layout_path,
        "<rml><head><link type=\"text/rcss\" "
        "href=\"project:/assets/ui/not-declared.rcss\"/></head><body/></rml>");
    require(missing_stylesheet.accepted &&
                std::any_of(missing_stylesheet.snapshot.diagnostics.begin(),
                            missing_stylesheet.snapshot.diagnostics.end(),
                            [](const auto& issue) {
                                return issue.code ==
                                           "authoring.rml.external_stylesheet_unresolved" &&
                                       issue.severity == "warning";
                            }),
            "Unresolvable RML stylesheet links expose targeted reference warnings");
    const auto linked_stylesheet = editor->stage_text_source(
        missing_stylesheet.snapshot.working_revision, layout_path,
        "<rml><head><link type=\"text/rcss\" href=\"layout.rcss\"/></head><body/></rml>");
    require(linked_stylesheet.accepted &&
                std::none_of(linked_stylesheet.snapshot.diagnostics.begin(),
                             linked_stylesheet.snapshot.diagnostics.end(),
                             [](const auto& issue) {
                                 return issue.code ==
                                        "authoring.rml.external_stylesheet_unresolved";
                             }),
            "Resolving the stylesheet link clears its reference warning");
    const auto removed_stylesheet = editor->stage_text_source(
        linked_stylesheet.snapshot.working_revision, layout_path, "<rml><body/></rml>");
    require(removed_stylesheet.accepted &&
                std::none_of(removed_stylesheet.snapshot.diagnostics.begin(),
                             removed_stylesheet.snapshot.diagnostics.end(),
                             [](const auto& issue) {
                                 return issue.code ==
                                        "authoring.rml.external_stylesheet_unresolved";
                             }),
            "Removing a formerly unresolved stylesheet link clears stale reference diagnostics");
    require(editor
                ->stage_text_source(removed_stylesheet.snapshot.working_revision, layout_path,
                                    layout_source)
                .accepted,
            "Restoring the RML source preserves later source tests");
    const std::string shared_rcss = "assets/ui/shared.rcss";
    const auto saved_rcss = read(temp.root / shared_rcss);
    const auto before_rcss = editor->source_analyses().at(shared_rcss).source_revision;
    const auto before_parent_rml =
        editor->source_analyses().at("assets/ui/counter.rml").source_revision;
    ValidationWorkCounters css_work;
    RoomSessionResult css_edit;
    {
        ScopedValidationWork measured(css_work);
        css_edit = editor->stage_text_source(editor->snapshot().working_revision, shared_rcss,
                                             saved_rcss + "\n/* stylesheet-only change */\n");
    }
    require(css_edit.accepted &&
                (!validation_counters_enabled || css_work.get<WorkCounter::ParsedRcss>() >= 1) &&
                css_work.get<WorkCounter::ParsedRml>() == 0 &&
                editor->source_analyses().at(shared_rcss).source_revision != before_rcss &&
                editor->source_analyses().at("assets/ui/counter.rml").source_revision ==
                    before_parent_rml,
            "Linked stylesheet edits reanalyze RCSS without reparsing an unchanged parent RML");
    require(editor->stage_text_source(css_edit.snapshot.working_revision, shared_rcss, saved_rcss)
                .accepted,
            "Reverting a linked stylesheet preserves independent downstream source tests");

    write(temp.root / path, "Text.tr(dynamic_value)\n");
    const auto observed = editor->observe_sources();
    require(std::find(observed.delta.changed.begin(), observed.delta.changed.end(), path) !=
                    observed.delta.changed.end() &&
                editor->source_analyses().at(path).source_revision !=
                    baseline.at(path).source_revision &&
                !editor->snapshot().valid,
            "External disk-only Lua changes invalidate the exact source analysis generation");
    const auto from_disk = ProjectSession::open(temp.root, error);
    require(
        from_disk && !from_disk->snapshot().valid,
        "A new CLI session sees the changed disk source rather than the editor's former overlay");
    write(temp.root / path, disk);
    editor->observe_sources();
    require(editor->snapshot().valid,
            "Restoring saved Lua re-admits its original native source diagnostics");
    TemporaryProject inline_fixture(fixture);
    write(inline_fixture.root / "records/scripts/notice-board.yaml",
          "id: notice-board\nlabel: notice-board\ndata:\n  source:\n"
          "    kind: inline-lua\n    source: 'return {}'\n");
    auto inlined = ProjectSession::open(inline_fixture.root, error);
    require(inlined != nullptr, error);
    const auto rejected = inlined->validate_project();
    require(!rejected.valid &&
                std::any_of(rejected.diagnostics.begin(), rejected.diagnostics.end(),
                            [](const auto& entry) {
                                return entry.path.starts_with("/scripts/notice-board/data/source");
                            }),
            "Persisted inline Lua Script Modules fail native workspace validation");
    const auto asset_rml = std::string("assets/ui/counter.rml");
    const auto saved_asset_rml = read(temp.root / asset_rml);
    const auto asset_overlay = editor->stage_text_source(
        editor->snapshot().working_revision, asset_rml,
        "<rml><body><button "
        "onclick=\"Text.msg('missing.asset.message')\">Click</button></body></rml>");
    require(asset_overlay.accepted && !asset_overlay.snapshot.valid &&
                std::any_of(asset_overlay.snapshot.diagnostics.begin(),
                            asset_overlay.snapshot.diagnostics.end(),
                            [&](const Diagnostic& issue) {
                                return issue.code ==
                                           "authoring.localization.lua_named_message_missing" &&
                                       issue.source_path == asset_rml &&
                                       issue.path.starts_with("/layouts/");
                            }) &&
                read(temp.root / asset_rml) == saved_asset_rml,
            "Asset-backed Layout RML is indexed and validated without disk writes");
    {
        TemporaryProject template_fixture(fixture);
        auto linked = ProjectSession::open(template_fixture.root, error);
        require(linked != nullptr, "Sparse Asset template indexing fixture opens");
        const auto template_path = std::string("assets/ui/counter-template.rml");
        const auto saved_template = read(template_fixture.root / template_path);
        const auto changed_template = linked->stage_text_source(
            0, template_path, "<rml><body><nt-tr>Unsaved template</nt-tr></body></rml>");
        require(changed_template.accepted &&
                    std::find(changed_template.affected_records.begin(),
                              changed_template.affected_records.end(),
                              "layouts/flow-counter") != changed_template.affected_records.end(),
                "Sparse string template reference contributes to consuming Layout ownership");
        const auto restored = linked->stage_text_source(changed_template.snapshot.working_revision,
                                                        template_path, saved_template);
        require(restored.accepted, "Template overlay restores before Asset retargeting");
        const auto retargeted = linked->patch(
            restored.snapshot.working_revision,
            {{RoomPatch::Operation::Replace, "/assets/counter-template/data/source/path",
              R"("assets/ui/counter.rml")"}});
        require(retargeted.accepted, "Dirty Asset source retargeting is accepted");
        const auto stale_template =
            linked->stage_text_source(retargeted.snapshot.working_revision, template_path,
                                      "<rml><body><nt-tr>Old Asset source</nt-tr></body></rml>");
        require(stale_template.accepted &&
                    std::find(stale_template.affected_records.begin(),
                              stale_template.affected_records.end(),
                              "layouts/flow-counter") == stale_template.affected_records.end(),
                "Dirty Asset retargeting removes the old source-to-Layout association");
    }
}

void typography_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    const auto file = temp.root / "typography.yaml";
    std::filesystem::remove(file);
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Cannot admit Project without Typography: " + error);
    auto prepare = [&]() {
        const auto prepared = project->prepare_complete_working(project->working_revision());
        require(prepared.accepted, "Cannot prepare Typography: " + prepared.error);
        return Json::parse(prepared.complete_project_json);
    };
    require(!prepare().contains("typography"), "Absent Typography retains engine defaults");
    auto added = project->patch(
        project->working_revision(),
        {{RoomPatch::Operation::Add, "/typography",
          R"({"defaultStyle":"body","styles":{"body":{"fontFamily":"sys","size":24}},"fallbackFontStack":[],"fontFamilies":{}})"}});
    require(added.accepted && added.snapshot.valid, "Typography add failed: " + added.error);
    require(!std::filesystem::exists(file), "Working Typography edit must not write disk");
    require(prepare().at("typography").at("defaultStyle") == "body",
            "Working Typography contributes to full preparation");
    auto save = [&]() {
        const auto result = project->save_owners(project->working_revision(), {"typography"}, false,
                                                 TransactionDecision::KeepComments);
        require(result.accepted, "Cannot save Typography: " + result.error);
    };
    save();
    require(std::filesystem::is_regular_file(file), "Typography source created atomically");
    require(read(file).find("fallbackFontStack:") == std::string::npos &&
                read(file).find("fontFamilies:") == std::string::npos,
            "New Typography source omits its default containers");
    project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Cannot reopen Typography: " + error);
    require(prepare().at("typography").at("styles").at("body").at("size") == 24,
            "Saved Typography admitted on reopen");
    const auto reject = [&](const std::string& value, std::string_view code) {
        const auto invalid = project->patch(
            project->working_revision(), {{RoomPatch::Operation::Replace, "/typography", value}});
        require(invalid.accepted && !invalid.snapshot.valid &&
                    std::any_of(invalid.snapshot.diagnostics.begin(),
                                invalid.snapshot.diagnostics.end(),
                                [&](const auto& diagnostic) { return diagnostic.code == code; }),
                "Typography must reject invalid semantic references: " + std::string(code));
        const auto restored = project->patch(
            project->working_revision(),
            {{RoomPatch::Operation::Replace, "/typography",
              R"({"defaultStyle":"body","styles":{"body":{"fontFamily":"sys","size":24}}})"}});
        require(restored.accepted && restored.snapshot.valid, "Typography recovery failed.");
    };
    reject(R"({"styles":{"a":{"extends":"b"},"b":{"extends":"a"}}})", "typography.extends_cycle");
    reject(R"({"styles":{"a":{"localeOverrides":{"zz-ZZ":{"sizeScale":1}}}}})",
           "typography.unknown_locale");
    reject(R"({"styles":{"a":{"fontFamily":"missing"}}})", "typography.unknown_family");
    reject(
        R"({"styles":{"a":{"material":{"material":{"$ref":{"collection":"materials","id":"missing"}}}}}})",
        "typography.unknown_material");
    auto edited =
        project->patch(project->working_revision(),
                       {{RoomPatch::Operation::Replace, "/typography/styles/body/size", "30"}});
    require(edited.accepted && edited.snapshot.valid, "Typography edit failed: " + edited.error);
    require(prepare().at("typography").at("styles").at("body").at("size") == 30,
            "Working Typography overrides the saved contribution");
    save();
    auto removed = project->patch(project->working_revision(),
                                  {{RoomPatch::Operation::Remove, "/typography", ""}});
    require(removed.accepted && removed.snapshot.valid,
            "Typography remove failed: " + removed.error);
    require(!prepare().contains("typography"), "Pending Typography deletion restores defaults");
    save();
    require(!std::filesystem::exists(file), "Typography source deleted atomically");
    require(!prepare().contains("typography"), "Deleted Typography removed from clean preparation");
}

void working_preparation_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto editor = ProjectSession::open(temp.root, error);
    require(editor != nullptr, "Cannot admit editor preparation: " + error);
    const auto baseline = editor->prepare_working(0);
    if (!baseline.accepted) {
        std::cerr << "Baseline preparation rejected: " << baseline.error << "\n";
        for (const auto& issue : baseline.diagnostics)
            std::cerr << issue.path << " [" << issue.code << "] " << issue.message << "\n";
    }
    require(baseline.accepted && Json::parse(baseline.record_overrides_json).empty() &&
                Json::parse(baseline.project_json).at("project").at("name") == "Feature Lab",
            "Saved Project preview baseline has no dirty native record overrides");
    const auto shader = std::string("shaders/lab-grade.fs.sc");
    const auto original_shader = read(temp.root / shader);
    require(baseline.source_revisions.contains(shader),
            "Saved shader sources participate in runtime preparation identity");
    write(temp.root / shader, original_shader + "\n// native-cache-invalidation\n");
    editor->observe_sources();
    const auto after_shader = editor->prepare_working(0);
    require(after_shader.accepted &&
                baseline.source_revisions.at(shader) != after_shader.source_revisions.at(shader),
            "Saved shader changes invalidate preview and Test runtime cache inputs");
    write(temp.root / shader, original_shader);
    editor->observe_sources();
    const auto changed =
        editor->patch(0, {{RoomPatch::Operation::Replace, "/project/name", R"("Dirty Project")"},
                          {RoomPatch::Operation::Replace, "/rooms/room-lifecycle-roundtrip/label",
                           R"("Dirty Room")"},
                          {RoomPatch::Operation::Replace, "/tests/world-composition-flow/label",
                           R"("Dirty Test")"}});
    require(changed.accepted && changed.snapshot.valid,
            "Native preview certification accepts dirty Manifest, Room and Test patches");
    const auto script_path = std::string("scripts/notice-board.lua");
    const auto saved_script = read(temp.root / script_path);
    const auto script = editor->stage_text_source(changed.snapshot.working_revision, script_path,
                                                  "local label = Text.tr('Working Message')\n");
    require(script.accepted && script.snapshot.valid,
            "Native working preparation accepts unsaved managed Lua source");
    const auto rml_path = std::string("records/layouts/notice-board/layout.rml");
    const auto saved_markup = read(temp.root / rml_path);
    const auto markup =
        editor->stage_text_source(script.snapshot.working_revision, rml_path,
                                  "<rml><body><nt-tr>Working UI</nt-tr></body></rml>");
    require(markup.accepted && markup.snapshot.valid,
            "Native working preparation accepts unsaved RML source");
    const auto prepared =
        editor->prepare_working(markup.snapshot.working_revision, "world-composition-flow");
    require(
        prepared.accepted && prepared.working_revision == markup.snapshot.working_revision &&
            Json::parse(prepared.project_json).at("project").at("name") == "Dirty Project" &&
            Json::parse(prepared.record_overrides_json)
                    .at("rooms")
                    .at("room-lifecycle-roundtrip")
                    .at("label") == "Dirty Room" &&
            Json::parse(prepared.record_overrides_json)
                    .at("tests")
                    .at("world-composition-flow")
                    .at("label") == "Dirty Test" &&
            Json::parse(prepared.record_overrides_json)
                    .at("layouts")
                    .at("notice-board")
                    .at("data")
                    .at("rml")
                    .at("sourceText") == "<rml><body><nt-tr>Working UI</nt-tr></body></rml>" &&
            prepared.text_overlays.at(script_path).find("Working Message") != std::string::npos &&
            prepared.source_revisions.contains("records/tests/world-composition-flow.yaml"),
        "Preview and Test preparations capture only native dirty sources, revisions and owners");
    require(!editor->prepare_working(changed.snapshot.working_revision).accepted &&
                !editor->prepare_working(markup.snapshot.working_revision, "absent-test").accepted,
            "Native preparation rejects stale generations and missing authored Tests");
    require(read(temp.root / script_path) == saved_script &&
                read(temp.root / rml_path) == saved_markup,
            "Unsaved preview sources never rewrite physical Project files");
    auto cli = ProjectSession::open(temp.root, error);
    require(cli && cli->prepare_working(0).accepted &&
                Json::parse(cli->prepare_working(0).project_json).at("project").at("name") ==
                    "Feature Lab",
            "Independent CLI admission sees only saved disk state, not editor preview");
    const auto invalid = editor->stage_text_source(markup.snapshot.working_revision, script_path,
                                                   "Text.tr(dynamic)\n");
    require(invalid.accepted && !invalid.snapshot.valid &&
                !editor->prepare_working(invalid.snapshot.working_revision).accepted,
            "Dirty source validation failures block preview and authored Test preparation");
    auto text_editor = ProjectSession::open(temp.root, error);
    require(text_editor != nullptr, "Native text Save opens independent Project session");
    const auto text_staged =
        text_editor->stage_text_source(text_editor->snapshot().working_revision, script_path,
                                       saved_script + "\n-- xxh source revision\n");
    require(text_staged.accepted && text_staged.snapshot.valid,
            "Valid native Lua overlay is available for XXH3-128 Save precondition");
    require(!text_editor
                    ->save_text_sources(text_staged.snapshot.working_revision, {script_path},
                                        {{script_path, "xxh3-128:" + std::string(32, '0')}})
                    .accepted &&
                read(temp.root / script_path) == saved_script,
            "Stale XXH3-128 precondition does not publish the staged text");
    const auto text_saved = text_editor->save_text_sources(
        text_staged.snapshot.working_revision, {script_path},
        {{script_path, noveltea::core::xxh3_128_revision(saved_script)}});
    require(text_saved.accepted &&
                read(temp.root / script_path) == saved_script + "\n-- xxh source revision\n" &&
                text_saved.snapshot.valid,
            "Editor native text Save accepts correct XXH3-128 precondition and publishes XXH3-128");
}

void source_watcher_races(const std::filesystem::path& fixture)
{
#ifdef __linux__
    constexpr std::string_view source = "scripts/notice-board.lua";
    constexpr std::string_view changed = "\n-- open file writer must invalidate before close\n";
    const auto check_changed = [=](SourceAuthority& authority, std::string_view original,
                                   std::string_view reason) {
        require(!authority.fence(), reason);
        const auto observed = authority.observe();
        const auto* current = authority.verified_source(source);
        require(observed.authoritative && !observed.unchanged &&
                    std::find(observed.delta.changed.begin(), observed.delta.changed.end(),
                              source) != observed.delta.changed.end() &&
                    current && current->bytes != original && current->bytes.ends_with(changed),
                "Watcher observation must replace stale Lua evidence with actual written bytes");
    };
    {
        TemporaryProject temp(fixture);
        std::string error;
        SourceAuthority authority(temp.root);
        require(authority.initialize(error), "Open-writer watcher fixture: " + error);
        const auto path = temp.root / source;
        const auto original = read(path);
        const int fd = ::open(path.c_str(), O_WRONLY | O_APPEND | O_CLOEXEC);
        require(fd >= 0, "Open tracked Lua writer");
        require(::write(fd, changed.data(), changed.size()) ==
                        static_cast<ssize_t>(changed.size()) &&
                    ::fsync(fd) == 0,
                "Tracked Lua writer has flushed without closing");
        check_changed(authority, original, "An open writer invalidates pinned source generation");
        ::close(fd);
    }
    {
        TemporaryProject temp(fixture);
        const auto lexical = temp.root / source;
        const auto original = read(lexical);
        const auto target = temp.root / "untracked/helper.lua";
        std::filesystem::create_directories(target.parent_path());
        std::filesystem::rename(lexical, target);
        std::filesystem::create_symlink("../untracked/helper.lua", lexical);
        std::string error;
        SourceAuthority authority(temp.root);
        require(authority.initialize(error), "In-root symlinked Lua source admitted: " + error);
        require(authority.fence(), "Unchanged symlinked source starts with valid evidence");
        const int fd = ::open(target.c_str(), O_WRONLY | O_APPEND | O_CLOEXEC);
        require(fd >= 0 &&
                    ::write(fd, changed.data(), changed.size()) ==
                        static_cast<ssize_t>(changed.size()) &&
                    ::fsync(fd) == 0,
                "Unwatched symlink target is modified through its resolved path");
        ::close(fd);
        check_changed(authority, original,
                      "Unwatched symlink targets cannot pass pinned publication fence");
        require(authority.fence(), "Reproved symlink bytes allow a new pinned generation");
        std::filesystem::remove(lexical);
        const auto removed = authority.observe();
        require(removed.authoritative &&
                    std::find(removed.delta.removed.begin(), removed.delta.removed.end(), source) !=
                        removed.delta.removed.end() &&
                    authority.fence(),
                "Deleted lexical symlinks revoke their stale target proof and membership");
    }
    {
        TemporaryProject temp(fixture);
        const auto lexical = temp.root / source;
        const auto target = temp.root / "untracked/not-yet-created.lua";
        std::filesystem::create_directories(target.parent_path());
        std::filesystem::remove(lexical);
        std::filesystem::create_symlink("../untracked/not-yet-created.lua", lexical);
        std::string error;
        SourceAuthority authority(temp.root);
        require(authority.initialize(error) && authority.fence(),
                "Missing contained file-symlink target remains tracked as absent: " + error);
        write(target, "return true\n");
        require(!authority.fence(),
                "Creating an unwatched symlink target invalidates the absent generation");
        const auto appeared = authority.observe();
        require(appeared.authoritative &&
                    std::find(appeared.delta.added.begin(), appeared.delta.added.end(), source) !=
                        appeared.delta.added.end() &&
                    authority.verified_source(source) != nullptr && authority.fence(),
                "New symlink target is re-admitted with exact source bytes");
    }
#else
    (void)fixture;
#endif
}

void dependency_mutation_graph_certification()
{
    // Graph acceptance for a cycle and a shared target is independent of
    // whether that target happens to exist on disk. Preserve old and new
    // identity edges so the live validator can invalidate only consumers.
    const auto exit_edges = [](std::string_view owner, std::string_view target) {
        return semantic_graph_record_dependencies(
            owner, "{\"label\":\"destination\",\"data\":{\"exits\":[{\"target\":{\"$ref\":{"
                   "\"collection\":\"rooms\",\"id\":\"" +
                       std::string(target) + "\"}}}]}}");
    };
    const auto assert_exit_edge = [&](std::string_view owner, std::string_view target) {
        const auto edges = exit_edges(owner, target);
        require(edges.size() == 1 && edges[0].target_owner == "rooms/" + std::string(target) &&
                    edges[0].target_impact_paths ==
                        std::vector<std::string>{"/rooms/" + std::string(target) + "/@identity"},
                "Room exit references consume target identity, not its label: " +
                    std::string(owner) + " -> " + std::string(target));
    };
    assert_exit_edge("rooms/entry", "rooms-target");
    assert_exit_edge("rooms/shared-consumer", "rooms-target");
    assert_exit_edge("rooms/rooms-target", "next");
    assert_exit_edge("rooms/next", "entry");
    const auto no_spurious_edge = semantic_graph_record_dependencies(
        "rooms/unrelated", R"({"label":"rooms-target","data":{}})");
    require(no_spurious_edge.empty(),
            "A Room label equal to a target ID is never a graph dependency");
}

void path_precise_manifest_mutations(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Path-precise mutation fixture admits: " + error);
    require(project->validate_project().valid, "Full baseline manifest validation is valid");
    const auto initial_revision = project->working_revision();
    const auto original_source = read(temp.root / "project.yaml");

    const auto changed = project->patch(
        initial_revision,
        {{RoomPatch::Operation::Replace, "/project/name", "\"Dependency-local title\""}});
    require(changed.accepted && changed.snapshot.dirty &&
                read(temp.root / "project.yaml") == original_source,
            "Working metadata mutation is not written until Save");
    const auto working = project->validate_working_project();
    const auto title_work = project->validation_work();
    require(working.valid && title_work.invalidated_owners == std::set<std::string>{"project"} &&
                title_work.rechecked_contributions == 0 &&
                title_work.retained_contributions > 200 &&
                title_work.global_stage_executions == 0 && title_work.global_stage_reuses == 1 &&
                !title_work.semantic_fallback_reasons.contains("manifest-global-input"),
            "Normalized Project title change retains typed and global contributions");

    const auto unchanged = project->patch(
        project->working_revision(),
        {{RoomPatch::Operation::Replace, "/project/name", "\"Dependency-local title\""}});
    require(unchanged.accepted && unchanged.affected_records.empty() &&
                unchanged.snapshot.working_revision == changed.snapshot.working_revision,
            "Repeated effective-value patch is a semantic and revision no-op");
    require(project->validate_working_project().valid &&
                project->validation_work().rechecked_contributions == 0 &&
                project->validation_work().diagnostic_assemblies == 0,
            "Unchanged normalized value retains the previous validated result");

    const auto saved = project->save_owners(project->working_revision(), {"project"}, false,
                                            TransactionDecision::KeepComments);
    require(saved.accepted && !saved.snapshot.dirty,
            "Scoped metadata Save commits an authoritative physical revision");
    auto cold = ProjectSession::open(temp.root, error);
    require(cold != nullptr, "Cold validator opens the saved metadata mutation");
    const auto cold_saved = cold->validate_project();
    const auto warm_saved = project->validate_project();
    const auto diagnostics = [](const RoomSessionSnapshot& snapshot) {
        std::vector<std::string> entries;
        for (const auto& issue : snapshot.diagnostics)
            entries.push_back(issue.code + "|" + issue.path + "|" + issue.message + "|" +
                              issue.severity + "|" + issue.source_path);
        return entries;
    };
    require(cold_saved.valid && warm_saved.valid &&
                cold_saved.normalized_json == warm_saved.normalized_json &&
                diagnostics(cold_saved) == diagnostics(warm_saved),
            "Incremental and cold Project metadata projections agree after Save");

    // Semantic settings are *not* presentation-only: keep the conservative
    // graph-wide recheck until their per-consumer roles are fully indexed.
    const auto semantic = project->patch(
        project->working_revision(),
        {{RoomPatch::Operation::Replace, "/settings/titleScreen/showProjectTitle", "false"}});
    require(semantic.accepted, "Actual manifest setting edit is accepted");
    require(
        project->validate_working_project().valid &&
            project->validation_work().rechecked_contributions > 200 &&
            project->validation_work().semantic_fallback_reasons.contains("manifest-global-input"),
        "Manifest semantic mutation still invalidates the conservative dependent set");
    const auto stale = project->patch(
        saved.snapshot.working_revision,
        {{RoomPatch::Operation::Replace, "/project/name", "\"Cannot publish stale\""}});
    require(!stale.accepted &&
                stale.snapshot.working_revision == semantic.snapshot.working_revision,
            "Rejected mutation cannot invalidate the admitted generation");
}

void path_precise_room_mutations(const std::filesystem::path& fixture)
{
    // Exercise the existing typed reverse ledger with unrelated Tests and
    // Interactions resident in the validated Project. A text-only Room edit
    // must not invalidate their target-identity contributions.
    TemporaryProject room_temp(fixture);
    std::string error;
    auto room = ProjectSession::open(room_temp.root, error);
    require(room && room->validate_project().valid,
            "Independent Room dependency fixture admits with full typed ledger");
    const auto room_owner = std::string("rooms/properties-and-traits");
    const auto room_path = room_temp.root / "records/rooms/properties-and-traits.yaml";
    const auto room_bytes = read(room_path);
    const auto room_changed =
        room->patch(room->working_revision(), {{RoomPatch::Operation::Replace,
                                                "/rooms/properties-and-traits/data/displayName",
                                                "\"Precise Room presentation\""}});
    require(room_changed.accepted && read(room_path) == room_bytes,
            "Room text edit is private to the working generation");
    const auto room_working = room->validate_working_project();
    const auto room_work = room->validation_work();
    std::string invalidated_detail;
    for (const auto& owner : room_work.invalidated_owners)
        invalidated_detail += owner + ";";
    require(room_working.valid && room_work.rechecked_contributions == 1 &&
                room_work.rechecked_contribution_owners.contains(room_owner) &&
                room_work.invalidated_owners == std::set<std::string>{room_owner} &&
                room_work.typed_change_paths > 0 && room_work.typed_consumer_invalidations == 0,
            "Normalized Room text delta invalidates only local record contribution: " +
                invalidated_detail +
                " rechecked=" + std::to_string(room_work.rechecked_contributions) +
                " paths=" + std::to_string(room_work.typed_change_paths) +
                " edges=" + std::to_string(room_work.typed_edges_considered) +
                " invalidations=" + std::to_string(room_work.typed_consumer_invalidations));
    const auto room_saved = room->save_owners(room->working_revision(), {room_owner}, false,
                                              TransactionDecision::KeepComments);
    require(room_saved.accepted, "Scoped Room Save publishes working text");
    auto cold = ProjectSession::open(room_temp.root, error);
    require(cold && cold->validate_project().valid &&
                cold->validate_project().normalized_json ==
                    room->validate_project().normalized_json,
            "Saved Room text has the same cold and incremental manifest projection");
    const auto before_description_bytes = read(room_path);
    const auto description_changed =
        room->patch(room->working_revision(),
                    {{RoomPatch::Operation::Replace,
                      "/rooms/properties-and-traits/data/description/source/text",
                      "\"A new localized description for path-precise validation\""}});
    require(description_changed.accepted && read(room_path) == before_description_bytes,
            "Structured Room description patch remains an unsaved working change");
    require(room->validate_working_project().valid &&
                room->validation_work().rechecked_contributions == 1 &&
                room->validation_work().typed_consumer_invalidations == 0 &&
                room->validation_work().invalidated_owners == std::set<std::string>{room_owner},
            "Structured Room text changes retain unrelated typed consumers");
    const auto described = room->save_owners(room->working_revision(), {room_owner}, false,
                                             TransactionDecision::KeepComments);
    require(described.accepted, "Structured Room description persists via scoped Save");
    cold = ProjectSession::open(room_temp.root, error);
    require(cold && cold->validate_project().valid &&
                cold->validate_project().normalized_json ==
                    room->validate_project().normalized_json,
            "Structured Room description retains cold authoritative parity");

    // Sparse default YAML and explicit effective defaults must invalidate
    // neither typed reference consumers nor the normalized dependency graph.
    const auto defaulted = room->patch(
        room->working_revision(),
        {{RoomPatch::Operation::Add, "/rooms/properties-and-traits/data/features", "[]"}});
    require(defaulted.accepted, "Empty default Room Features can be made explicit");
    require(room->validate_working_project().valid &&
                room->validation_work().typed_consumer_invalidations == 0,
            "An explicit empty Features default does not invalidate typed consumers");

    // Dirty invalid→repaired reference and cold authoritative parity on the same
    // disposable Project without copying Feature Lab two more times.
    const auto missing_target =
        room->patch(room->working_revision(), {{RoomPatch::Operation::Replace,
                                                "/rooms/properties-and-traits/data/exits/0/target",
                                                "\"nonexistent-room-ref\""}});
    require(missing_target.accepted, "Missing Room reference can be staged for repair");
    const auto invalid_working = room->validate_working_project();
    require(!invalid_working.valid, "Missing working Room reference produces a diagnostic");
    const auto repaired =
        room->patch(room->working_revision(),
                    {{RoomPatch::Operation::Replace,
                      "/rooms/properties-and-traits/data/exits/0/target", "\"feature-lab-home\""}});
    require(repaired.accepted && room->validate_working_project().valid,
            "Repairing the Room reference retracts stale dependent diagnostics");
    room.reset();
    auto physical_source = read(room_path);
    const auto old_ref = physical_source.find("target: feature-lab-home");
    require(old_ref != std::string::npos, "Physical Room reference fixture has expected target");
    physical_source.replace(old_ref, std::strlen("target: feature-lab-home"),
                            "target: nonexistent-room-ref");
    write(room_path, physical_source);
    auto cold_invalid = ProjectSession::open(room_temp.root, error);
    require(cold_invalid != nullptr, "Physical invalid Project admits for diagnostics: " + error);
    const auto cold_invalid_result = cold_invalid->validate_project();
    const auto signatures = [](const RoomSessionSnapshot& snapshot) {
        std::multiset<std::string> entries;
        for (const auto& issue : snapshot.diagnostics)
            entries.insert(issue.code + "|" + issue.path + "|" + issue.severity);
        return entries;
    };
    require(!cold_invalid_result.valid &&
                signatures(invalid_working) == signatures(cold_invalid_result),
            "Incremental missing-reference diagnostics agree with cold disk validation");
}

void patch_publication_differential(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project && project->inspect_record("rooms/properties-and-traits").accepted,
            "Patch publication fixture admits a Room: " + error);
    const auto display = std::string("/rooms/properties-and-traits/data/displayName");
    const auto description =
        std::string("/rooms/properties-and-traits/data/description/source/text");
    const auto signature = [](const std::vector<Diagnostic>& diagnostics) {
        std::vector<std::string> result;
        for (const auto& diagnostic : diagnostics)
            result.push_back(diagnostic.path + "|" + diagnostic.code + "|" + diagnostic.message +
                             "|" + diagnostic.severity + "|" + diagnostic.source_path);
        return result;
    };
    const auto assert_snapshot = [&](const RoomSessionSnapshot& actual) {
        const auto fresh = project->snapshot();
        require(actual.working_revision == fresh.working_revision &&
                    actual.source_json == fresh.source_json &&
                    actual.normalized_json == fresh.normalized_json &&
                    actual.baseline_json == fresh.baseline_json && actual.dirty == fresh.dirty &&
                    actual.valid == fresh.valid &&
                    actual.conflicting_paths == fresh.conflicting_paths &&
                    signature(actual.diagnostics) == signature(fresh.diagnostics),
                "Cached native Patch publication must equal a fresh Project snapshot");
    };
    const auto patch = [&](const std::vector<RoomPatch>& changes, bool expect_reuse) {
        const auto before = project->snapshot();
        ValidationWorkCounters work;
        RoomSessionResult result;
        {
            ScopedValidationWork measured(work);
            result = project->patch(project->working_revision(), changes);
        }
        require(result.accepted, "Patch publication fixture mutation accepted: " + result.error);
        if constexpr (validation_counters_enabled)
            require(work.get<WorkCounter::ProjectPatchOwnerClones>() == 1,
                    "Single Room Patch clones only that Room, even with other admitted owners");
        if (expect_reuse && project->source_watcher_proof_available())
            require(work.get<WorkCounter::ProjectPatchBaselineReuses>() == 1,
                    "Second unsaved Patch reuses source-proven publication baseline");
        assert_snapshot(result.snapshot);
        const auto before_sig = signature(before.diagnostics);
        const auto after_sig = signature(result.snapshot.diagnostics);
        std::vector<std::string> added, removed;
        for (const auto& current : after_sig)
            if (std::find(before_sig.begin(), before_sig.end(), current) == before_sig.end())
                added.push_back(current);
        for (const auto& prior : before_sig)
            if (std::find(after_sig.begin(), after_sig.end(), prior) == after_sig.end())
                removed.push_back(prior);
        require(signature(result.diagnostics_added) == added &&
                    signature(result.diagnostics_removed) == removed,
                "Cached native Patch diagnostic deltas agree with fresh before/after snapshots");
        return result;
    };

    const auto first =
        patch({{RoomPatch::Operation::Replace, display, "\"Publication one\""}}, false);
    const auto second =
        patch({{RoomPatch::Operation::Replace, description, "\"Publication two\""}}, true);
    require(second.snapshot.working_revision == first.snapshot.working_revision + 1,
            "Successive Room fields preserve exact native revisions");
    const auto invalid = patch({{RoomPatch::Operation::Replace, display, "7"}}, true);
    require(!invalid.snapshot.valid && !invalid.diagnostics_added.empty(),
            "Invalid but editable Room Patch adds diagnostics");
    const auto fixed = patch({{RoomPatch::Operation::Replace, display, "\"Repaired\""}}, true);
    require(fixed.snapshot.valid && !fixed.diagnostics_removed.empty(),
            "Repair retracts exactly the old Room diagnostics");
    const auto same = patch({{RoomPatch::Operation::Replace, display, "\"Repaired\""}}, false);
    require(same.snapshot.working_revision == fixed.snapshot.working_revision,
            "No-op Patch preserves working revision");

    require(project->inspect_record("rooms/feature-lab-home").accepted,
            "Second Room can be inspected between Patch commands");
    const auto after_inspection =
        patch({{RoomPatch::Operation::Replace, description, "\"After inspect\""}}, false);
    require(after_inspection.snapshot.working_revision == fixed.snapshot.working_revision + 1,
            "Inspection does not consume a mutation revision");
    const auto inverse =
        patch({{RoomPatch::Operation::Replace, description, "\"Publication two\""}}, true);
    require(inverse.snapshot.valid, "Undo-style inverse Patch restores the edited Room value");

    const auto label = "/rooms/properties-and-traits/label";
    const auto original_label =
        Json::parse(project->record_snapshot("rooms/properties-and-traits")->source_json)
            .at("label")
            .to_string();
    for (const auto& value : {std::string("\"Presentation metadata\""), original_label}) {
        ValidationWorkCounters work;
        RoomSessionResult result;
        {
            ScopedValidationWork measured(work);
            result = project->patch(project->working_revision(),
                                    {{RoomPatch::Operation::Replace, label, value}});
        }
        require(result.accepted, "Scalar Room metadata Patch is accepted");
        assert_snapshot(result.snapshot);
        if constexpr (validation_counters_enabled)
            if (project->source_watcher_proof_available())
                require(work.get<WorkCounter::ProjectPatchDiagnosticReuses>() == 1 &&
                            work.get<WorkCounter::ProjectSnapshotAssemblies>() == 0 &&
                            work.get<WorkCounter::EditorRecordContributionChecks>() == 0 &&
                            work.get<WorkCounter::ProjectPatchOwnerClones>() == 1,
                        "Scalar metadata Patch and inverse avoid unrelated diagnostic work");
    }

    const auto other_before = project->record_snapshots().at("rooms/feature-lab-home");
    const auto other_label = Json::parse(other_before.source_json).at("label").to_string();
    const auto mixed = project->patch(
        project->working_revision(),
        {{RoomPatch::Operation::Replace, "/rooms/feature-lab-home/label", "\"Temporary label\""},
         {RoomPatch::Operation::Replace, "/rooms/feature-lab-home/label", other_label},
         {RoomPatch::Operation::Replace, description, "\"Mixed batch\""}});
    const auto other_after = project->record_snapshots().at("rooms/feature-lab-home");
    require(mixed.accepted &&
                mixed.affected_records == std::vector<std::string>{"rooms/properties-and-traits"} &&
                other_before.source_json == other_after.source_json &&
                other_before.working_revision == other_after.working_revision,
            "Net-unchanged owners in an effective batch keep their local revision");
    assert_snapshot(mixed.snapshot);

    const auto prior = project->snapshot();
    const auto owners_before_failure = project->record_snapshots();
    const auto failed =
        project->patch(project->working_revision(),
                       {{RoomPatch::Operation::Replace, display, "\"Must roll back\""},
                        {RoomPatch::Operation::Replace,
                         "/rooms/not-an-admitted-room/data/displayName", "\"Cannot commit\""}});
    require(!failed.accepted && failed.snapshot.working_revision == prior.working_revision,
            "Failed multi-owner batch is atomic");
    assert_snapshot(failed.snapshot);
    const auto owners_after_failure = project->record_snapshots();
    require(owners_before_failure.size() == owners_after_failure.size(),
            "Failed Patch preserves the admitted owner set");
    for (const auto& [owner, before] : owners_before_failure) {
        const auto& after = owners_after_failure.at(owner);
        require(before.source_json == after.source_json &&
                    before.baseline_json == after.baseline_json &&
                    before.normalized_json == after.normalized_json &&
                    before.working_revision == after.working_revision &&
                    before.disk_source_revision == after.disk_source_revision &&
                    before.dirty == after.dirty &&
                    before.conflicting_paths == after.conflicting_paths &&
                    signature(before.diagnostics) == signature(after.diagnostics),
                "Failed Patch preserves every admitted owner's working and saved state");
    }

    // A physical mutation revokes even an otherwise eligible publication
    // baseline. The existing source CAS must reject an edit against old YAML.
    const auto room_path = temp.root / "records/rooms/properties-and-traits.yaml";
    write(room_path, read(room_path) + "\n# external edit\n");
    ValidationWorkCounters external_work;
    RoomSessionResult conflicted;
    {
        ScopedValidationWork measured(external_work);
        conflicted =
            project->patch(project->working_revision(),
                           {{RoomPatch::Operation::Replace, description, "\"Stale source\""}});
    }
    require(!conflicted.accepted &&
                conflicted.error.find("External source conflict") != std::string::npos &&
                external_work.get<WorkCounter::ProjectPatchBaselineReuses>() == 0,
            "External source edit invalidates reused baseline and preserves source CAS");
    assert_snapshot(conflicted.snapshot);
}

void typed_reference_invalidation_roundtrip(const std::filesystem::path& fixture)
{
    const auto typed = semantic_graph_record_dependencies(
        "tests/review-test",
        R"({"data":{"steps":[{"expectations":[{"type":"active-flow","operator":"eq","activeFlow":{"kind":"scene","flowId":"review-isolated"}},{"type":"current-room","operator":"eq","currentRoom":{"roomId":"test-room"}},{"type":"property","property":{"scope":"global","propertyId":"test-variable"}},{"type":"layout","layout":{"layoutId":"test-layout"}}]}],"finalExpectations":[{"type":"active-flow","operator":"ne","activeFlow":{"kind":"dialogue","flowId":"test-dialogue"}}]},"label":"review-isolated"})");
    require(typed.size() == 5, "Test graph recognizes only five typed expectation references");
    const auto contains_identity = [&](std::string_view target) {
        return std::any_of(typed.begin(), typed.end(), [&](const auto& edge) {
            return edge.target_owner == target &&
                   edge.target_impact_paths ==
                       std::vector<std::string>{"/" + std::string(target) + "/@identity"};
        });
    };
    for (const auto target :
         {"scenes/review-isolated", "rooms/test-room", "variables/test-variable",
          "layouts/test-layout", "dialogues/test-dialogue"})
        require(contains_identity(target), "Test field identity is typed: " + std::string(target));

    TemporaryProject temp(fixture);
    const auto isolated = temp.root / "records/scenes/review-isolated.yaml";
    auto source = read(temp.root / "records/scenes/director-blank.yaml");
    require(source.starts_with("id: director-blank\n"), "Isolated Scene source can be cloned");
    source.replace(0, std::strlen("id: director-blank"), "id: review-isolated");
    write(isolated, source);

    const auto test_path = temp.root / "records/tests/runtime-diagnostics-ui.yaml";
    auto test_source = read(test_path);
    const auto position = test_source.find("flowId: runtime-diagnostics");
    require(position != std::string::npos, "Feature Lab has an active-flow Test expectation");
    test_source.replace(position, std::strlen("flowId: runtime-diagnostics"),
                        "flowId: review-isolated");
    write(test_path, test_source);

    std::string error;
    auto resident = ProjectSession::open(temp.root, error);
    require(resident != nullptr, "Isolated typed reference fixture admits: " + error);
    require(resident->validate_project().valid,
            "An isolated Scene referenced by a Test is initially valid");
    require(resident->validate_clean_project().snapshot.valid,
            "Typed Test reference fixture publishes a portable valid generation");
    auto imported = ProjectSession::open(temp.root, error);
    const bool imported_hit = imported && imported->validate_clean_project().cache_hit;
    require(
        imported_hit,
        "An independent native session hydrates typed Test edges from portable cache: " + error +
            " writer=" + std::to_string(resident->owns_clean_cache_lease()) + " ledger=" +
            std::to_string(std::filesystem::is_regular_file(
                temp.root / ".noveltea/cache/authoring/native-clean-current.json")) +
            " rebuilt=" +
            std::to_string(imported ? imported->validation_work().rechecked_records : 0));
    const auto signature = [](const RoomSessionSnapshot& snapshot) {
        std::vector<std::string> result;
        for (const auto& issue : snapshot.diagnostics)
            result.push_back(issue.code + "|" + issue.path + "|" + issue.message + "|" +
                             issue.severity + "|" + issue.source_path + "|" +
                             (issue.line ? std::to_string(*issue.line) : "") + "|" +
                             (issue.column ? std::to_string(*issue.column) : ""));
        return result;
    };
    const auto test_diagnostic = [](const RoomSessionSnapshot& snapshot) {
        return std::any_of(snapshot.diagnostics.begin(), snapshot.diagnostics.end(),
                           [](const Diagnostic& issue) {
                               return issue.code == "authoring.test.reference-missing" &&
                                      issue.path == "/tests/runtime-diagnostics-ui/data/steps/2/"
                                                    "expectations/1/activeFlow/flowId";
                           });
    };

    // A presentation-only change must not consume the Test's identity-only
    // edge or replace its retained valid diagnostic contribution.
    auto relabeled = source;
    const auto label = relabeled.find("label: director-blank");
    require(label != std::string::npos, "Isolated Scene presentation label exists");
    relabeled.replace(label, std::strlen("label: director-blank"),
                      "label: Isolated presentation edit");
    write(isolated, relabeled);
    require(resident->validate_project().valid &&
                resident->validation_work().rechecked_contributions == 1,
            "Unconsumed Scene label rechecks only its own semantic contribution");

    std::filesystem::remove(isolated);
    const auto missing = resident->validate_project();
    require(!missing.valid && test_diagnostic(missing) &&
                resident->validation_work().rechecked_contributions > 0,
            "Deleting a Scene revokes the cached valid Test expectation");
    require(
        resident->validation_work().semantic_fallback_reasons.contains("test-identity-inventory"),
        "A record inventory change explains its conservative Test recheck");
    const auto missing_retained = resident->validate_project();
    require(!missing_retained.valid && test_diagnostic(missing_retained) &&
                resident->validation_work().rechecked_contributions == 0,
            "Unchanged invalid Test diagnostics are retained without rechecking");
    auto cold = ProjectSession::open(temp.root, error);
    require(cold && signature(cold->validate_project()) == signature(missing),
            "Missing-Scene warm and cold diagnostics agree in order and locations");
    const auto imported_missing = imported->validate_project();
    require(test_diagnostic(imported_missing) && signature(imported_missing) == signature(missing),
            "Portable-hydrated Test reverse edges also revoke stale success after Scene deletion");
    write(isolated, source);
    const auto restored = resident->validate_project();
    cold = ProjectSession::open(temp.root, error);
    require(restored.valid && !test_diagnostic(restored) && cold &&
                signature(cold->validate_project()) == signature(restored),
            "Restoring the Scene retracts the missing Test diagnostic with cold parity");

    // Rewire the expectation to a different existing Scene. The old identity
    // must no longer invalidate this Test when it disappears.
    const auto old_flow = test_source.find("flowId: review-isolated");
    require(old_flow != std::string::npos, "Isolated Test reference can be rewired");
    test_source.replace(old_flow, std::strlen("flowId: review-isolated"), "flowId: director-blank");
    write(test_path, test_source);
    require(resident->validate_project().valid, "Rewired Test expectation is valid");
    std::filesystem::remove(isolated);
    const auto rewired = resident->validate_project();
    cold = ProjectSession::open(temp.root, error);
    require(rewired.valid && !test_diagnostic(rewired) && cold &&
                signature(cold->validate_project()) == signature(rewired),
            "Deleting the former Scene target leaves the rewired Test valid");
}

void project_validation_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    // SourceAuthority's semantic registry must pin exact bytes to each
    // observed revision and replace the entry after physical changes.
    {
        SourceAuthority authority(temp.root);
        std::string source_error;
        require(authority.initialize(source_error),
                "Physical Project source registry initializes: " + source_error);
        const auto initial_generation = authority.revision_generation();
        const auto* initial =
            authority.verified_source("records/rooms/room-lifecycle-roundtrip.yaml");
        require(initial != nullptr, "Initial physical room source is retained");
        ValidationWorkCounters quiet_work;
        SourceObservation quiet;
        {
            ScopedValidationWork measure(quiet_work);
            quiet = authority.observe();
        }
#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__)
        // Windows journals are optional (remote/FAT volumes fall back to full scans).
        // FSEvents and inotify provide equivalent warm source-inventory reuse when healthy.
        const bool supports_fence = authority.fence();
        if (supports_fence) {
            require(quiet.authoritative && quiet.unchanged &&
                        authority.revision_generation() == initial_generation &&
                        authority.verified_source("records/rooms/room-lifecycle-roundtrip.yaml") ==
                            initial &&
                        (!validation_counters_enabled ||
                         (quiet_work.get<WorkCounter::SourceCaptures>() == 1 &&
                          quiet_work.get<WorkCounter::DirectoryEnumerations>() == 0 &&
                          quiet_work.get<WorkCounter::FileByteReads>() == 0 &&
                          quiet_work.get<WorkCounter::ContentHashes>() == 0 &&
                          quiet_work.get<WorkCounter::ParsedYaml>() == 0)),
                    "Healthy watcher reuses unchanged directory and source evidence without IO");
            require(authority.fence(), "Quiet resident generation has an unchanged watcher epoch");
            const auto healthy_epoch = authority.watch_epoch();
            require(authority.observe().authoritative && authority.watch_epoch() == healthy_epoch,
                    "Healthy repeated observations retain reusable watcher proof epoch");
            authority.coverage_lost();
            require(authority.watch_epoch() != healthy_epoch && authority.observe().authoritative &&
                        authority.watch_epoch() != healthy_epoch &&
                        authority.revision_generation() == initial_generation,
                    "Lost watcher coverage revokes all resident binary font proofs even with "
                    "unchanged physical metadata");
            authority.hint("records/rooms/room-lifecycle-roundtrip.yaml");
            require(!authority.fence(),
                    "An explicitly reported source path revokes the pinned publication epoch");
            require(authority.observe().authoritative,
                    "Revoked pinned source generation is re-admitted before further reads");
            authority.hint(".");
            require(!authority.fence(),
                    "A Project-root event revokes the pinned inventory rather than reusing it");
            const auto root_event = authority.observe();
            require(root_event.authoritative && root_event.full_rescan &&
                        authority.verified_source("records/rooms/room-lifecycle-roundtrip.yaml") !=
                            nullptr,
                    "Root notifications require complete, safe source readmission");
            authority.hint(".");
            const auto direct_root_event = authority.observe();
            require(direct_root_event.authoritative && direct_root_event.full_rescan &&
                        authority.verified_source("records/rooms/room-lifecycle-roundtrip.yaml") !=
                            nullptr,
                    "Direct root notifications cannot invalidate their own inventory iterator");
        } else {
            require(quiet.authoritative && quiet.unchanged,
                    "Unavailable platform watcher retains safe full source observation");
        }
#else
        require(quiet.authoritative && quiet.unchanged,
                "Platform without native watchers retains conservative physical observation");
#endif
        const auto scripts = temp.root / "scripts";
        const auto relocated_scripts = temp.root / "scripts-observer-relocated";
        std::filesystem::rename(scripts, relocated_scripts);
        std::filesystem::create_directory(scripts);
        write(scripts / "replacement.lua", "return true\n");
        const auto replaced = authority.observe();
        require(replaced.authoritative &&
                    std::find(replaced.delta.added.begin(), replaced.delta.added.end(),
                              "scripts/replacement.lua") != replaced.delta.added.end() &&
                    std::find(replaced.delta.removed.begin(), replaced.delta.removed.end(),
                              "scripts/notice-board.lua") != replaced.delta.removed.end(),
                "Replacing a top-level watched source directory refreshes its entire membership");
        std::filesystem::remove_all(scripts);
        std::filesystem::rename(relocated_scripts, scripts);
        require(authority.observe().authoritative &&
                    authority.verified_revisions()->contains("scripts/notice-board.lua"),
                "Restoring top-level source directory restores its watched source inventory");
        const std::string owner = "records/rooms/room-lifecycle-roundtrip.yaml";
        const auto before = read(temp.root / owner);
        const auto* first = authority.verified_source(owner);
        require(first && first->yaml && first->yaml->accepted && first->bytes == before &&
                    first->revision == exact_source_revision(before),
                "Verified source entry pins exact bytes, revision and YAML locations");
        require(first->size == before.size() &&
                    first->modified == std::filesystem::last_write_time(temp.root / owner),
                "Verified source retains exact file metadata with observed bytes");
        const auto previous_time = first->modified;
        const auto previous_bytes = first->bytes;
        const auto previous_revision = first->revision;
        const auto previous_generation = authority.revision_generation();
        std::filesystem::last_write_time(temp.root / owner,
                                         previous_time - std::chrono::seconds(2));
        authority.hint(owner);
        const auto metadata_observation = authority.observe();
        const auto* timestamp_only = authority.verified_source(owner);
        require(metadata_observation.authoritative && metadata_observation.delta.changed.empty() &&
                    authority.revision_generation() == previous_generation && timestamp_only &&
                    timestamp_only->revision == previous_revision &&
                    timestamp_only->modified ==
                        std::filesystem::last_write_time(temp.root / owner) &&
                    timestamp_only->bytes == previous_bytes &&
                    previous_time != timestamp_only->modified,
                "Timestamp-only notification updates retained metadata without changing source "
                "identity");
        const auto original_revision = previous_revision;
        write(temp.root / owner, before + "\n# physical generation change\n");
        const auto observed = authority.observe();
        const auto* changed = authority.verified_source(owner);
        require(observed.authoritative && changed && changed->yaml && changed->yaml->accepted &&
                    authority.revision_generation() != previous_generation &&
                    changed->revision != original_revision &&
                    changed->bytes == before + "\n# physical generation change\n",
                "Physical edit replaces source evidence even when normalized YAML is unchanged");
        const auto changed_generation = authority.revision_generation();
        write(temp.root / owner, before);
        require(authority.observe().authoritative && authority.verified_source(owner) &&
                    authority.revision_generation() != changed_generation &&
                    authority.verified_source(owner)->revision == original_revision,
                "Restoring exact source bytes restores their verified identity");
        const auto restored_generation = authority.revision_generation();
        write(temp.root / owner, before + "\n# acknowledged XXH3 write\n");
        require(authority.acknowledge_own_write(
                    owner, noveltea::core::xxh3_128_revision(read(temp.root / owner))) &&
                    authority.revision_generation() != restored_generation,
                "Native source observer accepts verified XXH3-128 own-write identity");
        const auto own_write_generation = authority.revision_generation();
        const auto own_observation = authority.observe();
        require(own_observation.authoritative && own_observation.delta.changed.empty() &&
                    authority.revision_generation() == own_write_generation,
                "Native source observer stores canonical XXH3-128 after own-write proof");
        write(temp.root / owner, before);
        require(authority.observe().authoritative,
                "Source observer restores original bytes after XXH3-128 certification");
    }
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Cannot admit full native validation: " + error);
    // Native worker diagnostics must consume the same immutable physical
    // capture as SourceAuthority. A subsequent edit cannot mutate its bytes
    // or revision; the next observation must discover the newer generation.
    {
        const std::string owner = "records/rooms/room-lifecycle-roundtrip.yaml";
        const auto original = read(temp.root / owner);
        const auto first_edit = original + "\n# native observer capture A\n";
        const auto second_edit = original + "\n# native observer capture B\n";
        write(temp.root / owner, first_edit);
        const auto first_observation = project->observe_sources();
        const auto* captured = project->verified_observed_source(owner);
        require(first_observation.authoritative && captured && captured->yaml &&
                    captured->yaml->accepted && captured->bytes == first_edit &&
                    first_observation.delta_revisions.at(owner) == captured->revision,
                "Project diagnostic capture uses exact observed bytes and revision");
        write(temp.root / owner, second_edit);
        require(captured->bytes == first_edit &&
                    captured->revision == exact_source_revision(first_edit),
                "Previously verified diagnostic bytes remain immutable after an external edit");
        const auto later = project->observe_sources();
        const auto* updated = project->verified_observed_source(owner);
        require(later.authoritative && updated && updated->bytes == second_edit &&
                    later.delta_revisions.at(owner) == updated->revision,
                "Next observer poll verifies the later external generation");
        write(temp.root / owner, original);
        require(project->observe_sources().authoritative,
                "Restored native Project source is verified before subsequent certification");
    }
    const auto cold = project->validate_project();
    if (!cold.valid)
        for (const auto& issue : cold.diagnostics)
            std::cerr << "Full Project diagnostic: " << issue.path << " [" << issue.code << "] "
                      << issue.message << '\n';
    require(cold.valid, "Feature Lab must pass complete cold native Project validation");
    require(project->validation_work().rechecked_records > 0,
            "Cold Project validation checks tracked record sources");
    ValidationWorkCounters repeated_work;
    RoomSessionSnapshot repeated;
    {
        ScopedValidationWork measure(repeated_work);
        repeated = project->validate_project();
    }
    require(!validation_counters_enabled || repeated_work.get<WorkCounter::SourceCaptures>() > 0,
            "Warm native validation still invokes source observation");
    require(repeated.valid && project->validation_work().rechecked_records == 0 &&
                project->validation_work().retained_records > 0,
            "Unchanged native validation retains every source contribution");

    const auto signature = [](const RoomSessionSnapshot& snapshot) {
        std::multiset<std::string> result;
        for (const auto& issue : snapshot.diagnostics)
            result.insert(issue.code + "|" + issue.path + "|" + issue.severity + "|" +
                          issue.source_path + "|" +
                          (issue.line ? std::to_string(*issue.line) : "") + "|" +
                          (issue.column ? std::to_string(*issue.column) : ""));
        return result;
    };
    const auto ordered_signature = [](const RoomSessionSnapshot& snapshot) {
        std::vector<std::string> result;
        for (const auto& issue : snapshot.diagnostics)
            result.push_back(issue.code + "|" + issue.path + "|" + issue.severity + "|" +
                             issue.message + "|" + issue.source_path + "|" +
                             (issue.line ? std::to_string(*issue.line) : "") + "|" +
                             (issue.column ? std::to_string(*issue.column) : ""));
        return result;
    };
    const auto media = temp.root / "assets/images/girl_normal.webp";
    const auto original_media = read(media);
    std::filesystem::remove(media);
    const auto removed_asset_observation = project->observe_sources();
    require(std::find(removed_asset_observation.delta.removed.begin(),
                      removed_asset_observation.delta.removed.end(),
                      "assets/images/girl_normal.webp") !=
                removed_asset_observation.delta.removed.end(),
            "Native watcher detects missing referenced binary before validation");
    const auto missing_media = project->validate_project();
    require(
        !missing_media.valid &&
            std::any_of(
                missing_media.diagnostics.begin(), missing_media.diagnostics.end(),
                [](const Diagnostic& issue) { return issue.code == "asset.source.missing"; }) &&
            project->validation_work().rechecked_records > 0,
        "A physical Asset deletion invalidates a resident full-Project proof without a YAML edit");
    write(media, original_media);
    const auto restored_media = project->validate_project();
    require(restored_media.valid && ordered_signature(restored_media) == ordered_signature(cold) &&
                project->validation_work().rechecked_contributions > 0,
            "Restoring physical Asset membership revalidates affected semantics and restores "
            "exact baseline diagnostics without needlessly reparsing records");
    require(project->validate_project().valid && project->validation_work().rechecked_records == 0,
            "Restored physical Asset proof is reusable after revalidation");
    // CLI-owned native validation and the opt-in editor addon use this same
    // disk-only cache boundary. A dirty editor view must never overwrite it.
    const auto cached_path = temp.root / ".noveltea/cache/authoring/native-clean-current.json";
    const auto published = project->validate_clean_project();
    require(!published.cache_hit && signature(published.snapshot) == signature(cold) &&
                std::filesystem::is_regular_file(cached_path),
            "Native resident validation publishes its exact clean generation");
    auto editor = ProjectSession::open(temp.root, error);
    require(editor != nullptr, "Clean editor Project can open: " + error);
    ValidationWorkCounters restored_work;
    ProjectSession::CleanValidation editor_hit;
    {
        ScopedValidationWork measured(restored_work);
        editor_hit = editor->validate_clean_project();
    }
    // Hashing the saved contributor bytes is necessary to bind their contents
    // to the exact source proof; it is not semantic revalidation or hydration.
    require(restored_work.get<WorkCounter::ParsedLua>() == 0 &&
                restored_work.get<WorkCounter::ParsedRml>() == 0 &&
                restored_work.get<WorkCounter::ParsedRcss>() == 0 &&
                editor->validation_work().rechecked_contributions == 0,
            "Cold ledger restoration must not hydrate and analyze unchanged record contents");
    require(editor_hit.cache_hit && signature(editor_hit.snapshot) == signature(cold),
            "Independently opened editor session consumes the native CLI generation");
    const std::string cache_room = "records/rooms/room-lifecycle-roundtrip.yaml";
    const auto cache_room_bytes = read(temp.root / cache_room);
    const auto before_label = cache_room_bytes.find("label: ");
    require(before_label != std::string::npos, "Cache fixture Room label is present");
    auto changed_label = cache_room_bytes;
    changed_label.replace(before_label, changed_label.find('\n', before_label) - before_label,
                          "label: Native cache changed");
    write(temp.root / cache_room, changed_label);
    const auto editor_first_change = editor->validate_clean_project();
    require(!editor_first_change.cache_hit && editor_first_change.snapshot.valid &&
                signature(editor_first_change.snapshot) == signature(cold) &&
                editor->validation_work().rechecked_records == 1 &&
                editor->validation_work().rechecked_contributions == 1 &&
                editor->validation_work().retained_records > 0,
            "First presentation-only disk edit after cross-host cache import rechecks one owner");
    auto independent_cli = ProjectSession::open(temp.root, error);
    require(independent_cli && !independent_cli->validate_clean_project().cache_hit,
            "Independent nonowner validates an edit without publishing its private ledger");
    require(project->validate_clean_project().snapshot.valid,
            "Original elected writer publishes the edited physical generation");
    independent_cli.reset();
    independent_cli = ProjectSession::open(temp.root, error);
    require(independent_cli && independent_cli->validate_clean_project().cache_hit,
            "New CLI reader consumes the elected writer's presentation-only generation");
    write(temp.root / cache_room, cache_room_bytes);
    const auto editor_revert = editor->validate_clean_project();
    require(!editor_revert.cache_hit && signature(editor_revert.snapshot) == signature(cold) &&
                editor->validation_work().rechecked_records == 1,
            "Reverting a cached presentation-only source retains contributor incrementality");
    require(project->validate_clean_project().snapshot.valid,
            "Elected writer publishes the restored physical generation");
    // The daemon's owner eviction/restart drops RAM state but the new owner
    // can still re-prove and reuse the unchanged portable exact result.
    independent_cli.reset();
    independent_cli = ProjectSession::open(temp.root, error);
    require(independent_cli && independent_cli->validate_clean_project().cache_hit,
            "Eviction and fresh daemon owner admission recheck physical cache proof");
    const auto cache_bytes = read(cached_path);
    const auto cache_value = Json::parse(cache_bytes);
    {
        auto inconsistent = cache_value;
        auto& contributors = inconsistent.at("resident").at("contributions");
        require(!contributors.empty(), "Cold cache fixture contains contributor records");
        auto& first = contributors.object_range().begin()->value();
        first.at("record").at("bytes") = "id: substituted-on-disk\n";
        write(cached_path, inconsistent.to_string());
        auto reopened = ProjectSession::open(temp.root, error);
        require(
            reopened && !reopened->validate_clean_project().cache_hit,
            "Cold cache rejects saved record bytes inconsistent with the proved source revision");
        write(cached_path, cache_bytes);
    }
    {
        auto inconsistent = cache_value;
        auto& contributors = inconsistent.at("resident").at("contributions");
        require(!contributors.empty(), "Cold cache fixture contains normalized contributors");
        contributors.object_range().begin()->value().at("record").at("normalized") = "null";
        write(cached_path, inconsistent.to_string());
        auto reopened = ProjectSession::open(temp.root, error);
        require(
            reopened && !reopened->validate_clean_project().cache_hit,
            "Cold cache rejects altered derived normalized data even with unchanged source bytes");
        write(cached_path, cache_bytes);
    }
    for (const auto& malformed :
         {cache_bytes.substr(0, cache_bytes.size() / 2), std::string("{\"contract\":null}")}) {
        write(cached_path, malformed);
        auto recovered = ProjectSession::open(temp.root, error);
        require(recovered && !recovered->validate_clean_project().cache_hit &&
                    signature(recovered->validate_project()) == signature(cold),
                "Truncated or malformed ledgers fall back to authoritative validation");
        write(cached_path, cache_bytes);
    }
    {
        auto malformed = cache_value;
        auto& contributors = malformed.at("resident").at("contributions");
        require(!contributors.empty(), "Cold certification fixture contains resident contributors");
        auto& first = contributors.object_range().begin()->value();
        first.at("dependencies") = Json::array();
        Json invalid_dependency = Json::object();
        invalid_dependency["owner"] = "rooms/other";
        invalid_dependency["paths"] = "wrong-type";
        first.at("dependencies").push_back(std::move(invalid_dependency));
        write(cached_path, malformed.to_string());
        auto recovered = ProjectSession::open(temp.root, error);
        require(recovered && !recovered->validate_clean_project().cache_hit &&
                    signature(recovered->validate_project()) == signature(cold),
                "Malformed semantic dependencies must reject the optional ledger before admission");
        write(cached_path, cache_bytes);
    }
    {
        auto publishing = ProjectSession::open(temp.root, error);
        require(publishing != nullptr, "Deferred-publisher fixture can open");
        const auto stale = publishing->validate_clean_project(false, true);
        require(stale.cache_hit && stale.deferred_exact_revisions.has_value(),
                "Cold publication returns a deferred generation token");
        publishing->source_watch_coverage_lost();
        auto refreshed = publishing->validate_clean_project(false, true);
        if (!refreshed.deferred_exact_revisions)
            refreshed = publishing->validate_clean_project(false, true);
        require(refreshed.deferred_exact_revisions.has_value() &&
                    refreshed.validation_generation != stale.validation_generation,
                "A new validated generation gets a distinct publication token");
        require(
            !publishing->publish_deferred_clean_validation(stale, *stale.deferred_exact_revisions),
            "A stale deferred result must not publish over a newer verified generation");
        require(publishing->publish_deferred_clean_validation(refreshed,
                                                              *refreshed.deferred_exact_revisions),
                "Rejecting a stale publication does not revoke the newer verified generation");
    }
    require(cache_value.at("sourceRevisionAlgorithm") == "xxh3-128" &&
                cache_value.at("assetProofAlgorithm") == "xxh3-128",
            "Native cache explicitly records both local hash algorithms");
    for (const auto& key : {"sourceRevisionAlgorithm", "assetProofAlgorithm"}) {
        auto corrupted = cache_value;
        corrupted[key] = "wrong-algorithm";
        write(cached_path, corrupted.to_string());
        auto incompatible = ProjectSession::open(temp.root, error);
        require(incompatible && !incompatible->validate_clean_project().cache_hit,
                "Native clean cache rejects evidence published under an incompatible algorithm");
        write(cached_path, cache_bytes);
    }
    const auto unsaved = editor->patch(
        editor->snapshot().working_revision,
        {{RoomPatch::Operation::Replace, "/rooms/room-lifecycle-roundtrip/label", "\"Unsaved\""}});
    require(unsaved.accepted, "Editor working copy can be patched independently");
    const auto private_result = editor->validate_clean_project();
    require(!private_result.cache_hit && read(cached_path) == cache_bytes,
            "Dirty editor validation remains private and does not replace clean cache bytes");
    // Working validation is private to the editor generation. A pinned,
    // unchanged Linux watcher epoch needs no additional physical source
    // captures, even though the working Room label differs from disk.
    {
        ValidationWorkCounters counts;
        ScopedValidationWork measured(counts);
        const auto working = editor->validate_working_project();
        require(working.valid && working.dirty &&
                    working.working_revision == editor->working_revision() &&
                    read(cached_path) == cache_bytes,
                "Unsaved Room label is validated without publishing disk cache");
#ifdef __linux__
        require(counts.get<WorkCounter::SourceCaptures>() == 0,
                "Unchanged working generation validates without disk source recapture");
#endif
    }
    const auto changed_again =
        editor->patch(editor->working_revision(),
                      {{RoomPatch::Operation::Replace, "/rooms/room-lifecycle-roundtrip/label",
                        "\"Unsaved again\""}});
    require(changed_again.accepted, "Second unsaved Room label edit is admitted");
    const auto working_again = editor->validate_working_project();
    require(working_again.valid && editor->validation_work().rechecked_records == 1 &&
                editor->validation_work().rechecked_contributions == 1 &&
                editor->validation_work().global_stage_reuses == 1 &&
                editor->validation_work().source_location_rebuilds == 0,
            "Editor label edit rechecks one contribution and reuses global/source locations");
    const auto stable_working = editor->validate_working_project();
    require(stable_working.valid && editor->validation_work().rechecked_records == 0 &&
                editor->validation_work().diagnostic_assemblies == 0,
            "Unchanged working generation retains its diagnostic result");

    const std::string overlay_path = "scripts/notice-board.lua";
    const auto original_overlay = read(temp.root / overlay_path);
    const auto staged_overlay = editor->stage_text_source(
        editor->working_revision(), overlay_path, original_overlay + "\nText.tr(dynamic)\n");
    require(staged_overlay.accepted, "Editor accepts private Lua source overlay");
    const auto invalid_overlay = editor->validate_working_project();
    require(!invalid_overlay.valid &&
                std::any_of(invalid_overlay.diagnostics.begin(), invalid_overlay.diagnostics.end(),
                            [](const Diagnostic& issue) {
                                return issue.code == "authoring.localization.lua_source_literal";
                            }) &&
                editor->validation_work().rechecked_records == 0 &&
                editor->validation_work().global_stage_executions == 0 &&
                editor->validation_work().global_stage_reuses == 1 &&
                editor->validation_work().localization_rebuilds == 0 &&
                read(temp.root / overlay_path) == original_overlay &&
                read(cached_path) == cache_bytes,
            "Unsaved Lua errors update working diagnostics only, without scanning records or disk "
            "writes");
    require(editor->stage_text_source(editor->working_revision(), overlay_path, original_overlay)
                    .accepted &&
                editor->validate_working_project().valid,
            "Undoing Lua overlay restores the retained working validation");
    const std::string rml_path = "records/layouts/notice-board/layout.rml";
    const auto original_rml = read(temp.root / rml_path);
    require(editor
                ->stage_text_source(
                    editor->working_revision(), rml_path,
                    "<rml><body><button onclick=\"Text.msg('absent.message')\">Review</button>"
                    "<script src=\"project:/scripts/not-declared.lua\" /></body></rml>")
                .accepted,
            "Editor stages working RML buffer without changing its disk source");
    const auto invalid_rml = editor->validate_working_project();
    require(!invalid_rml.valid &&
                std::any_of(invalid_rml.diagnostics.begin(), invalid_rml.diagnostics.end(),
                            [&](const Diagnostic& issue) {
                                return issue.code ==
                                           "authoring.localization.lua_named_message_missing" &&
                                       issue.source_path == rml_path;
                            }) &&
                editor->validation_work().rechecked_records == 0 &&
                editor->validation_work().global_stage_executions == 0 &&
                editor->validation_work().global_stage_reuses == 1 &&
                editor->validation_work().localization_rebuilds == 0 &&
                read(temp.root / rml_path) == original_rml && read(cached_path) == cache_bytes,
            "Working RML references invalidate their analysis but not disk contributors");
    require(
        editor->stage_text_source(editor->working_revision(), rml_path, original_rml).accepted &&
            editor->validate_working_project().valid,
        "RML undo restores working validation without a disk write");
    const std::string rcss_path = "records/layouts/notice-board/layout.rcss";
    const auto original_rcss = read(temp.root / rcss_path);
    const auto rcss_staged =
        editor->stage_text_source(editor->working_revision(), rcss_path,
                                  original_rcss + "\n/* saved-style preview edit */\n");
    require(rcss_staged.accepted, "Editor stages an RCSS source independently of its RML");
    const auto changed_rcss = editor->validate_working_project();
    require(changed_rcss.valid && editor->validation_work().rechecked_records == 0 &&
                editor->validation_work().global_stage_executions == 0 &&
                editor->validation_work().global_stage_reuses == 1 &&
                editor->validation_work().localization_rebuilds == 0 &&
                read(temp.root / rcss_path) == original_rcss,
            "RCSS contents affect preview, not unchanged parent RML or localization");
    require(
        editor->stage_text_source(editor->working_revision(), rcss_path, original_rcss).accepted &&
            editor->validate_working_project().valid,
        "Restored RCSS retains the working validation proof");
    auto cli = ProjectSession::open(temp.root, error);
    require(cli != nullptr && cli->validate_clean_project().cache_hit,
            "CLI Project still consumes the clean generation after an unsaved editor edit");

    // Unlike an imported result, this independently validated warm owner has
    // real in-memory dependency contributions for all tracked record families.
    write(temp.root / cache_room, changed_label);
    const auto incremental = project->validate_clean_project();
    require(!incremental.cache_hit && incremental.snapshot.valid &&
                project->validation_work().rechecked_records == 1,
            "One disk Room edit invalidates only its existing resident validation record");
    cli = ProjectSession::open(temp.root, error);
    require(cli != nullptr && cli->validate_clean_project().cache_hit,
            "Editor-written native generation is reusable by an independent CLI owner");
    write(temp.root / cache_room, cache_room_bytes);
    require(project->validate_clean_project().snapshot.valid,
            "Restored disk source regenerates the original clean cache proof");
    write(cached_path, "{\"schema\":\"noveltea.authoring-cache\"}\n");
    cli = ProjectSession::open(temp.root, error);
    require(cli && !cli->validate_clean_project().cache_hit,
            "Legacy or malformed validation cache is rejected without a migration reader");
    project->source_watch_coverage_lost();
    const auto recovered_authority = project->validate_clean_project();
    require(!recovered_authority.cache_hit && recovered_authority.snapshot.valid &&
                project->validation_work().rechecked_records > 0,
            "Watch coverage loss requires a fresh native validation before result reuse");

    const std::string path = "scripts/notice-board.lua";
    const auto original = read(temp.root / path);
    write(temp.root / path, original + "\nText.tr(dynamic)\n");
    const auto separately_observed = project->observe_sources();
    require(std::find(separately_observed.delta.changed.begin(),
                      separately_observed.delta.changed.end(),
                      path) != separately_observed.delta.changed.end(),
            "The independent native watcher observes the edited Lua source");
    const auto after_invalid = project->validate_project();
    require(!after_invalid.valid &&
                std::any_of(after_invalid.diagnostics.begin(), after_invalid.diagnostics.end(),
                            [](const Diagnostic& issue) {
                                return issue.code == "authoring.localization.lua_source_literal";
                            }) &&
                project->validation_work().global_stage_executions == 0 &&
                project->validation_work().global_stage_reuses == 1 &&
                project->validation_work().localization_rebuilds == 0,
            "Changed Lua source revokes old valid diagnostic proof");
    require(project->validation_work().rechecked_records == 0,
            "Source-only edit does not reparse unrelated YAML records");
    auto fresh = ProjectSession::open(temp.root, error);
    require(fresh != nullptr && signature(fresh->validate_project()) == signature(after_invalid),
            "Cold and warm invalid Lua diagnostics have identical codes and navigation");
    write(temp.root / path, original);
    const auto repaired = project->validate_project();
    require(repaired.valid && signature(repaired) == signature(cold),
            "Repairing one Lua source withdraws only its stale diagnostics");

    const auto saved_rml = read(temp.root / rml_path);
    write(temp.root / rml_path,
          "<rml><head><link type=\"text/rcss\" "
          "href=\"project:/assets/ui/missing-from-layout.rcss\"/></head><body/></rml>");
    const auto broken_rml = project->validate_project();
    const auto rml_work = project->validation_work();
    require(std::any_of(broken_rml.diagnostics.begin(), broken_rml.diagnostics.end(),
                        [&](const Diagnostic& issue) {
                            return issue.code == "authoring.rml.external_stylesheet_unresolved" &&
                                   issue.source_path == rml_path;
                        }) &&
                rml_work.rechecked_records == 0 && rml_work.global_stage_executions == 0 &&
                rml_work.global_stage_reuses == 1 && rml_work.localization_rebuilds == 0,
            "Saved RML link edits recheck their own references without global validation: " +
                std::to_string(rml_work.rechecked_records) + "/" +
                std::to_string(rml_work.global_stage_executions) + "/" +
                std::to_string(rml_work.global_stage_reuses) + "/" +
                std::to_string(rml_work.localization_rebuilds));
    write(temp.root / rml_path, saved_rml);
    require(project->validate_project().valid &&
                project->validation_work().global_stage_reuses == 1,
            "Repaired RML links withdraw stale warnings");

    const auto saved_rcss = read(temp.root / rcss_path);
    const auto previous_rml_analysis = project->source_analyses().at(rml_path).source_revision;
    write(temp.root / rcss_path, saved_rcss + "\n/* saved-file RCSS edit */\n");
    ValidationWorkCounters rcss_work;
    RoomSessionSnapshot saved_css_result;
    {
        ScopedValidationWork measured(rcss_work);
        saved_css_result = project->validate_project();
    }
    require(saved_css_result.valid && project->validation_work().rechecked_records == 0 &&
                project->validation_work().global_stage_executions == 0 &&
                project->validation_work().global_stage_reuses == 1 &&
                project->validation_work().localization_rebuilds == 0 &&
                rcss_work.get<WorkCounter::ParsedRml>() == 0 &&
                project->source_analyses().at(rml_path).source_revision == previous_rml_analysis,
            "Saved RCSS changes retain the parent's RML analysis and global diagnostics");
    write(temp.root / rcss_path, saved_rcss);
    require(project->validate_project().valid,
            "Restored RCSS retains the clean Project diagnostics");

    const std::string record_path = "records/rooms/room-lifecycle-roundtrip.yaml";
    const auto original_room = read(temp.root / record_path);
    const auto label_position = original_room.find("label: ");
    require(label_position != std::string::npos, "Room fixture needs a sparse label");
    auto relabeled = original_room;
    const auto label_end = relabeled.find('\n', label_position);
    relabeled.replace(label_position, label_end - label_position, "label: Incremental Room");
    write(temp.root / record_path, relabeled);
    const auto changed_room = project->validate_project();
    require(changed_room.valid && project->validation_work().rechecked_records == 1 &&
                project->validation_work().retained_records > 0 &&
                project->validation_work().rechecked_contributions == 1 &&
                project->validation_work().retained_contributions > 0 &&
                project->validation_work().global_stage_executions == 0 &&
                project->validation_work().global_stage_reuses == 1 &&
                project->validation_work().diagnostic_assemblies == 1,
            "One presentation edit rechecks its contribution and reuses global diagnostics");
    const auto unchanged_after_label = project->validate_project();
    require(ordered_signature(unchanged_after_label) == ordered_signature(changed_room) &&
                project->validation_work().global_stage_executions == 0 &&
                project->validation_work().diagnostic_assemblies == 0 &&
                project->validation_work().source_location_rebuilds == 0,
            "Unchanged resident validation assembles no diagnostics or source locations");
    fresh = ProjectSession::open(temp.root, error);
    require(fresh && signature(fresh->validate_project()) == signature(changed_room),
            "Changed Room cold/warm semantic diagnostics agree");
    write(temp.root / record_path, original_room);
    require(project->validate_project().valid, "Reverted Room returns to original valid state");

    // Typed validation edges are the native semantic graph's edges, not a
    // second index of every string that resembles a record ID.
    const auto typed = semantic_graph_record_dependencies(
        "animations/typed-test",
        R"({"label":"ui-pattern","data":{"motions":[{"frames":[{"image":"ui-pattern"}]}]}})");
    require(typed.size() == 1 && typed.front().target_owner == "assets/ui-pattern" &&
                typed.front().target_impact_paths ==
                    std::vector<std::string>{"/assets/ui-pattern/data/kind"},
            "Only graph-admitted Animation image fields create Asset validation dependencies");
    const auto flow_edges = semantic_graph_record_dependencies(
        "scenes/typed-test",
        R"({"label":"director-inherited","data":{"events":[{"type":"call-scene","scene":"director-inherited"}]}})");
    require(flow_edges.size() == 1 &&
                flow_edges.front().target_owner == "scenes/director-inherited" &&
                std::find(flow_edges.front().target_impact_paths.begin(),
                          flow_edges.front().target_impact_paths.end(),
                          "/scenes/director-inherited/data/inputs") !=
                    flow_edges.front().target_impact_paths.end(),
            "Scalar Flow calls use the same typed graph and Scene input dependency paths");

    const auto asset_path = temp.root / "records/assets/ui-pattern.yaml";
    const auto original_asset = read(asset_path);
    auto asset_label = original_asset;
    const auto asset_label_position = asset_label.find("label: ui-pattern");
    require(asset_label_position != std::string::npos, "Typed Asset fixture label exists");
    asset_label.replace(asset_label_position, std::strlen("label: ui-pattern"),
                        "label: A different presentation label");
    write(asset_path, asset_label);
    const auto label_only = project->validate_project();
    require(label_only.valid && project->validation_work().rechecked_records == 1 &&
                project->validation_work().rechecked_contributions == 1 &&
                project->validation_work().global_stage_executions == 1,
            "Asset label edits recheck no typed Animation consumers but retain global scrutiny");
    auto asset_kind = asset_label;
    const auto kind_position = asset_kind.find("kind: image");
    require(kind_position != std::string::npos, "Typed Asset fixture kind exists");
    asset_kind.replace(kind_position, std::strlen("kind: image"), "kind: audio");
    write(asset_path, asset_kind);
    const auto changed_kind = project->validate_project();
    const auto typed_work = project->validation_work();
    require(!changed_kind.valid && typed_work.rechecked_records == 1 &&
                typed_work.rechecked_contributions > 1 &&
                std::any_of(changed_kind.diagnostics.begin(), changed_kind.diagnostics.end(),
                            [](const Diagnostic& issue) {
                                return issue.path.starts_with("/animations/custom-board-loop/");
                            }),
            "Changing consumed Asset kind rechecks its typed Animation and diagnostics");
    auto independent = ProjectSession::open(temp.root, error);
    require(independent && ordered_signature(independent->validate_project()) ==
                               ordered_signature(changed_kind),
            "Changed typed-dependency diagnostics match fresh validation including order and "
            "locations");
    write(asset_path, original_asset);
    require(project->validate_project().valid &&
                signature(project->validate_project()) == signature(cold),
            "Restored typed Asset target revokes its stale dependent diagnostics");

    std::filesystem::remove(asset_path);
    const auto missing_identity = project->validate_project();
    require(!missing_identity.valid && project->validation_work().rechecked_contributions > 1,
            "A present-to-missing typed target invalidates previously resolved consumers");
    write(asset_path, original_asset);
    const auto restored_identity = project->validate_project();
    require(restored_identity.valid && signature(restored_identity) == signature(cold) &&
                project->validation_work().rechecked_contributions > 1,
            "A missing-to-present target invalidates previously unresolved consumers");

    // Rewiring drops the old reverse edge as well as admitting the new edge.
    // A later change to the former target must not diagnose the rewired
    // Animation; a change to the new target must diagnose it.
    const auto animation_path = temp.root / "records/animations/custom-board-loop.yaml";
    const auto original_animation = read(animation_path);
    auto rewired_animation = original_animation;
    std::size_t replacement = 0;
    for (std::size_t at = 0;
         (at = rewired_animation.find("image: ui-pattern", at)) != std::string::npos;) {
        rewired_animation.replace(at, std::strlen("image: ui-pattern"),
                                  "image: pilot-button-sprite");
        at += std::strlen("image: pilot-button-sprite");
        ++replacement;
    }
    require(replacement == 3, "Animation fixture has three image references to rewire");
    write(animation_path, rewired_animation);
    require(project->validate_project().valid, "Rewired Animation target remains valid");
    write(asset_path, asset_kind);
    const auto old_target_changed = project->validate_project();
    require(std::none_of(old_target_changed.diagnostics.begin(),
                         old_target_changed.diagnostics.end(),
                         [](const Diagnostic& issue) {
                             return issue.path.starts_with("/animations/custom-board-loop/");
                         }),
            "Rewired Animation no longer consumes old Asset identity");
    write(asset_path, original_asset);
    require(project->validate_project().valid, "Old Asset target can be restored");
    const auto new_asset_path = temp.root / "records/assets/pilot-button-sprite.yaml";
    const auto original_new_asset = read(new_asset_path);
    auto changed_new_asset = original_new_asset;
    const auto new_kind = changed_new_asset.find("kind: image");
    require(new_kind != std::string::npos, "Rewired target is a valid image Asset");
    changed_new_asset.replace(new_kind, std::strlen("kind: image"), "kind: audio");
    write(new_asset_path, changed_new_asset);
    const auto new_target_changed = project->validate_project();
    require(!new_target_changed.valid &&
                std::any_of(new_target_changed.diagnostics.begin(),
                            new_target_changed.diagnostics.end(),
                            [](const Diagnostic& issue) {
                                return issue.path.starts_with("/animations/custom-board-loop/");
                            }),
            "Rewired Animation now consumes new Asset identity");
    write(new_asset_path, original_new_asset);
    write(animation_path, original_animation);
    require(project->validate_project().valid &&
                signature(project->validate_project()) == signature(cold),
            "Reverting both sides of a typed reference restores original diagnostics");

    write(temp.root / record_path, "not: [valid\n");
    const auto broken = project->validate_project();
    require(!broken.valid && std::any_of(broken.diagnostics.begin(), broken.diagnostics.end(),
                                         [&](const Diagnostic& issue) {
                                             return issue.source_path == record_path &&
                                                    issue.severity == "error";
                                         }),
            "Invalid edited YAML revokes its record and supplies a physical diagnostic");
    require(!ProjectSession::open(temp.root, error),
            "Mutable Project admission still rejects malformed saved YAML");
    const auto cold_invalid = ProjectSession::validate_cold_project(temp.root, error);
    require(cold_invalid.has_value(), "Cold invalid YAML Project must remain inspectable");
    const auto cold_broken = signature(*cold_invalid);
    const auto warm_broken = signature(broken);
    if (cold_broken != warm_broken) {
        std::vector<std::string> cold_only, warm_only;
        std::set_difference(cold_broken.begin(), cold_broken.end(), warm_broken.begin(),
                            warm_broken.end(), std::back_inserter(cold_only));
        std::set_difference(warm_broken.begin(), warm_broken.end(), cold_broken.begin(),
                            cold_broken.end(), std::back_inserter(warm_only));
        for (const auto& issue : cold_only)
            std::cerr << "Cold-only diagnostic: " << issue << '\n';
        for (const auto& issue : warm_only)
            std::cerr << "Warm-only diagnostic: " << issue << '\n';
    }
    require(cold_broken == warm_broken,
            "Cold and warm invalid-YAML diagnostics agree including physical owner attribution");
    const auto retained_invalid = project->validate_project();
    require(!retained_invalid.valid && signature(retained_invalid) == warm_broken,
            "Stable invalid physical evidence retains the complete diagnostic proof");
    require(project->validation_work().rechecked_records == 0 &&
                project->validation_work().retained_records > 0,
            "Stable invalid physical evidence does not reparse unchanged YAML owners");
    write(temp.root / record_path, original_room);
    const auto restored = project->validate_project();
    fresh = ProjectSession::open(temp.root, error);
    require(restored.valid && fresh != nullptr &&
                signature(fresh->validate_project()) == signature(restored),
            "Cold and incremental Project diagnostics agree after YAML repair");
    std::filesystem::remove(temp.root / path);
    const auto missing = project->validate_project();
    require(!missing.valid && std::any_of(missing.diagnostics.begin(), missing.diagnostics.end(),
                                          [&](const Diagnostic& issue) {
                                              return issue.source_path == path &&
                                                     issue.severity == "error";
                                          }),
            "Missing declared physical Lua source revokes saved validation proof");
    write(temp.root / path, original);
    require(project->validate_project().valid,
            "Reinstating a missing Lua source restores a complete valid generation");

    const std::string optional_chunk = "i18n/assets/fr-CA.yaml";
    const auto optional_source = read(temp.root / optional_chunk);
    std::filesystem::remove(temp.root / optional_chunk);
    const auto without_chunk = project->validate_project();
    require(without_chunk.valid &&
                std::none_of(without_chunk.diagnostics.begin(), without_chunk.diagnostics.end(),
                             [&](const Diagnostic& issue) {
                                 return issue.source_path == optional_chunk &&
                                        issue.code == "source.yaml";
                             }),
            "Removing an optional localization chunk revokes its contribution, not its validity");
    write(temp.root / optional_chunk, optional_source);
    require(project->validate_project().valid,
            "An added optional localization chunk is admitted in the same resident session");

    const auto dirty = project->patch(
        project->snapshot().working_revision,
        {{RoomPatch::Operation::Replace, "/rooms/room-lifecycle-roundtrip/label", "\"Mine\""}});
    require(dirty.accepted, "A Room may retain unsaved changes beside full validation");
    write(temp.root / record_path, relabeled);
    const auto conflicted = project->validate_project();
    require(!conflicted.valid &&
                std::any_of(conflicted.diagnostics.begin(), conflicted.diagnostics.end(),
                            [&](const Diagnostic& issue) {
                                return issue.code == "source.conflict" &&
                                       issue.source_path == record_path;
                            }) &&
                project->record_snapshots().at("rooms/room-lifecycle-roundtrip").dirty,
            "External edits cannot replace an unsaved record's validation evidence");
}

void clean_cache_alias_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto editor = ProjectSession::open(temp.root, error);
    require(editor != nullptr, "Cannot admit initial Project for path-alias cache check");
    const auto first = editor->validate_clean_project();
    require(!first.cache_hit && first.snapshot.valid,
            "Initial native Project clean validation publishes cache");

    // File timestamp changes alone do not invalidate a byte-exact cache.
    // This matters for Windows Editor/CLI interop: timestamps can change
    // independently of the canonical contents that the ledger fingerprints.
    const auto manifest = temp.root / "project.yaml";
    const auto saved_timestamp = std::filesystem::last_write_time(manifest);
    std::filesystem::last_write_time(manifest, saved_timestamp - std::chrono::seconds(10));
    auto metadata_only = ProjectSession::open(temp.root, error);
    require(metadata_only && metadata_only->validate_clean_project().cache_hit,
            "Identical manifest bytes with changed metadata retain the exact clean cache hit");
    metadata_only.reset();

#ifdef _WIN32
    const auto cache_path = temp.root / ".noveltea/cache/authoring/native-clean-current.json";
    auto same_directory = Json::parse(read(cache_path));
    const auto exact_root = same_directory.at("projectRoot").as<std::string>();
    auto differently_cased_root = exact_root;
    const auto component = differently_cased_root.rfind("noveltea-project-session-");
    require(component != std::string::npos, "Expected a known certification Project basename");
    differently_cased_root[component] = 'N';
    require(differently_cased_root != exact_root &&
                std::filesystem::equivalent(differently_cased_root, temp.root),
            "Windows path-case alias must resolve to the same physical Project");
    same_directory["projectRoot"] = differently_cased_root;
    auto same_directory_payload = same_directory;
    same_directory_payload.erase("payloadRevision");
    same_directory_payload.erase("stageRevision");
    same_directory_payload.erase("stages");
    same_directory["payloadRevision"] =
        noveltea::core::xxh3_128_revision(same_directory_payload.to_string());
    write(cache_path, same_directory.to_string() + "\n");
    auto same_directory_import = ProjectSession::open(temp.root, error);
    require(same_directory_import && same_directory_import->validate_clean_project().cache_hit,
            "Case-different Windows spelling must not reject a same-directory cache");
    same_directory_import.reset();

    // A forged but well-formed ledger with an unrelated *existing* directory
    // must still be refused, even if its payload digest is recomputed.
    same_directory["projectRoot"] = temp.root.parent_path().generic_string();
    same_directory_payload = same_directory;
    same_directory_payload.erase("payloadRevision");
    same_directory_payload.erase("stageRevision");
    same_directory_payload.erase("stages");
    same_directory["payloadRevision"] =
        noveltea::core::xxh3_128_revision(same_directory_payload.to_string());
    write(cache_path, same_directory.to_string() + "\n");
    auto wrong_directory_import = ProjectSession::open(temp.root, error);
    require(wrong_directory_import && !wrong_directory_import->validate_clean_project().cache_hit,
            "A different physical Project must never import another cache entry");
    wrong_directory_import.reset();

    same_directory["projectRoot"] = exact_root;
    same_directory_payload = same_directory;
    same_directory_payload.erase("payloadRevision");
    same_directory_payload.erase("stageRevision");
    same_directory_payload.erase("stages");
    same_directory["payloadRevision"] =
        noveltea::core::xxh3_128_revision(same_directory_payload.to_string());
    write(cache_path, same_directory.to_string() + "\n");
#endif

    auto alternate = temp.root;
#ifdef _WIN32
    const auto short_path = [](const std::filesystem::path& input) {
        const auto& wide = input.native();
        const DWORD length = GetShortPathNameW(wide.c_str(), nullptr, 0);
        if (!length || length > 32768)
            return input;
        std::wstring buffer(length, L'\0');
        const DWORD written = GetShortPathNameW(wide.c_str(), buffer.data(), length);
        if (!written || written >= length)
            return input;
        buffer.resize(written);
        return std::filesystem::path(buffer);
    };
    alternate = short_path(temp.root);
    if (alternate == temp.root)
        alternate = short_path(temp.root.parent_path()) / temp.root.filename();
    require(std::filesystem::equivalent(alternate, temp.root),
            "Windows short path must denote the exact original Project directory");
#endif
    auto cli = ProjectSession::open(alternate, error);
    require(cli != nullptr, "Cannot admit Project through alternate canonical path");
    const auto imported = cli->validate_clean_project();
    require(imported.cache_hit && imported.snapshot.valid,
            "Long and 8.3 Windows path aliases must share the exact native clean cache");
    const auto cached =
        Json::parse(read(temp.root / ".noveltea/cache/authoring/native-clean-current.json"));
    require(cached.at("projectRoot").is_string() &&
                cached.at("projectRoot").as<std::string>().find('~') == std::string::npos,
            "Native cache root must not retain a Windows short-name alias");
}

void missing_record_inspection_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto session = ProjectSession::open(temp.root, error);
    require(session != nullptr, "Cannot admit Project for missing-record inspection");
    const auto missing = session->inspect_record("rooms/missing");
    require(!missing.accepted && missing.error == "Record does not exist.",
            "Missing Room must return a normal failed inspection without throwing");
    const auto valid = session->inspect_record("rooms/dependent");
    require(valid.accepted, "Failed Room inspection must not poison subsequent valid inspections");
}

void malformed_sibling_scoped_read_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    const auto room = temp.root / "records/rooms/dependent.yaml";
    const auto original = read(room);
    write(room, "broken: [\n");

    // Full Project admission must still reject an unrelated malformed Room,
    // but must not throw: the CLI can then fall back to a scoped record read.
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(!project && error.starts_with("Invalid record YAML: records/rooms/"),
            "Malformed sibling rejects full Project admission without throwing: " + error);
    auto script = RoomSession::open_record(temp.root, "scripts", "bootstrap", error);
    require(script != nullptr && script->snapshot().valid,
            "Valid Script can still be inspected with an unrelated malformed Room");

    write(room, original);
    project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Repair restores full Project admission: " + error);
}

void clean_cache_recovery_roundtrip(const std::filesystem::path& fixture)
{
    {
        // The first cache import deliberately remains lazy. A Room label
        // mutation *before* the next semantic validation must hydrate the
        // old contributors before deciding whether localization/global
        // stages can be reused. This is a real-world race when the daemon
        // returns a disk ledger hit and an editor Save follows immediately.
        TemporaryProject label_temp(fixture);
        std::string label_error;
        auto publisher = ProjectSession::open(label_temp.root, label_error);
        require(publisher && publisher->validate_clean_project().snapshot.valid,
                "Lazy-label fixture publishes its exact clean generation");
        publisher.reset();
        auto lazy = ProjectSession::open(label_temp.root, label_error);
        require(lazy && lazy->validate_clean_project().cache_hit,
                "Lazy-label fixture imports exact contributor evidence");
        const auto room_path = label_temp.root / "records/rooms/dependent.yaml";
        const auto before = read(room_path);
        auto after = before;
        const auto label = after.find("label: ");
        require(label != std::string::npos, "Lazy-label fixture has a Room label");
        const auto end = after.find('\n', label);
        after.replace(label, end == std::string::npos ? std::string::npos : end - label,
                      "label: Updated title");
        write(room_path, after);
        const auto edited = lazy->validate_clean_project();
        const auto work = lazy->validation_work();
        require(edited.snapshot.valid && !edited.cache_hit && work.rechecked_records == 1 &&
                    work.rechecked_contributions == 1 && work.global_stage_reuses == 1 &&
                    work.global_stage_executions == 0 && work.localization_rebuilds == 0,
                "Lazy clean-ledger hydration preserves presentation-only Room semantics "
                "without rebuilding localization/global stages");
    }
    TemporaryProject temp(fixture);
    std::string error;
    auto daemon_owner = ProjectSession::open(temp.root, error);
    require(daemon_owner != nullptr, "Native daemon admission failed: " + error);
    const auto cold = daemon_owner->validate_clean_project();
    require(!cold.cache_hit && cold.snapshot.valid,
            "First daemon-owned generation is validated without an imported cache");

    // Closing the only owner simulates eviction and daemon process restart.
    daemon_owner.reset();
    auto editor = ProjectSession::open(temp.root, error);
    require(editor && editor->validate_clean_project().cache_hit,
            "A new editor host imports the daemon's exact clean generation");
    editor->source_watch_coverage_lost();
    const auto observed = editor->observe_sources();
    require(observed.full_rescan && observed.authoritative,
            "A separate native worker poll consumes the lost-coverage hint");
    const auto recovered = editor->validate_clean_project();
    require(!recovered.cache_hit && recovered.snapshot.valid &&
                editor->validation_work().rechecked_records > 0,
            "Watcher coverage loss forces full resident revalidation, not stale cache reuse");
    auto restarted_daemon = ProjectSession::open(temp.root, error);
    require(restarted_daemon && restarted_daemon->validate_clean_project().cache_hit,
            "Fresh daemon owner reuses the newly certified physical generation");
    // The cache is optional: an unwritable authoring cache directory must not
    // turn otherwise valid source and diagnostics into a validation failure.
    restarted_daemon.reset();
    editor.reset(); // Release the writer before the test replaces optional storage.
    std::filesystem::remove_all(temp.root / ".noveltea/cache/authoring");
    write(temp.root / ".noveltea/cache/authoring", "blocked cache directory\n");
    auto unavailable_cache = ProjectSession::open(temp.root, error);
    require(unavailable_cache && unavailable_cache->validate_clean_project().snapshot.valid,
            "Unavailable optional cache storage does not prevent authoritative validation");
}

void clean_cache_correctness_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto project = ProjectSession::open(temp.root, error);
    require(project != nullptr, "Cannot open cache-correctness fixture: " + error);
    require(project->inspect_record("rooms/dependent").accepted,
            "Inspected Room must remain in the editor's working inventory");
    require(project->validate_clean_project().snapshot.valid, "Initial Project is valid");
    auto imported = ProjectSession::open(temp.root, error);
    require(imported != nullptr && imported->validate_clean_project().cache_hit,
            "An independent clean host rehydrates verified native contributors");
    // A replaced Asset can preserve both file size and timestamp. A separate
    // reader must reject the clean cache even when watcher metadata is silent.
    const auto asset_path = temp.root / "assets/data/probe.txt";
    const auto original_asset = read(asset_path);
    const auto original_time = std::filesystem::last_write_time(asset_path);
    require(!original_asset.empty(), "Fixture provides a physical Asset");
    auto replaced_asset = original_asset;
    replaced_asset[replaced_asset.size() / 2] ^= 1;
    write(asset_path, replaced_asset);
    std::filesystem::last_write_time(asset_path, original_time);
    auto replaced_host = ProjectSession::open(temp.root, error);
    require(replaced_host != nullptr && !replaced_host->validate_clean_project().cache_hit,
            "Clean cache rejects same-size, timestamp-restored physical Asset changes");
    write(asset_path, original_asset);
    std::filesystem::last_write_time(asset_path, original_time);
    require(read(asset_path) == original_asset,
            "Restored physical Asset bytes match the previously imported cache generation");
    const auto room_path = temp.root / "records/rooms/dependent.yaml";
    const auto original = read(room_path);
    auto invalid = original;
    const auto marker = invalid.find("referenceSize: [1920, 1080]");
    require(marker != std::string::npos, "Fixture Room has a positive presentation width");
    invalid.replace(marker, std::string("referenceSize: [1920, 1080]").size(),
                    "referenceSize: [-1, 1080]");
    write(room_path, invalid);
    const auto first = project->validate_clean_project();
    const auto has_width_error = [](const RoomSessionSnapshot& snapshot) {
        return !snapshot.valid &&
               std::any_of(
                   snapshot.diagnostics.begin(), snapshot.diagnostics.end(),
                   [](const Diagnostic& issue) { return issue.code == "schema.exclusiveMinimum"; });
    };
    require(has_width_error(first.snapshot), "First invalid disk revision is diagnosed");
    const auto imported_change = imported->validate_clean_project();
    require(has_width_error(imported_change.snapshot) &&
                imported->validation_work().rechecked_records == 1 &&
                imported->validation_work().retained_records > 0,
            "Restored Asset bytes do not spuriously invalidate an imported record; only the "
            "changed Room rechecks, while unrelated records remain retained");
    const auto repeated = project->validate_clean_project();
    require(has_width_error(repeated.snapshot) &&
                project->validation_work().rechecked_records == 0 &&
                project->validation_work().rechecked_contributions == 0,
            "An unchanged stale clean inspected owner must retain invalid disk diagnostics and "
            "reuse all validated contributions");
    const auto unchanged_again = project->validate_clean_project();
    require(has_width_error(unchanged_again.snapshot) &&
                project->validation_work().rechecked_records == 0 &&
                project->validation_work().rechecked_contributions == 0,
            "Repeated unchanged validation must not invalidate stale clean inspected owners");
    auto other_host = ProjectSession::open(temp.root, error);
    require(other_host != nullptr, "Another host can open the invalid-record Project");
    const auto shared = other_host->validate_clean_project();
    require(shared.cache_hit && other_host->validation_work().rechecked_contributions == 0 &&
                shared.snapshot.diagnostics.size() == first.snapshot.diagnostics.size(),
            "Deterministic invalid diagnostics survive a cold ledger restart without execution");
    for (std::size_t i = 0; i < shared.snapshot.diagnostics.size(); ++i) {
        const auto& restored = shared.snapshot.diagnostics[i];
        const auto& original = first.snapshot.diagnostics[i];
        require(restored.path == original.path && restored.code == original.code &&
                    restored.message == original.message &&
                    restored.severity == original.severity &&
                    restored.source_path == original.source_path &&
                    restored.line == original.line && restored.column == original.column,
                "Restored invalid diagnostics preserve exact ordering and source locations");
    }
    require(has_width_error(shared.snapshot),
            "Shared cache must never publish a false-success validation result");
    write(room_path, original);
    require(project->validate_clean_project().snapshot.valid,
            "Repairing the physical Room revokes the invalid diagnostics");
    const auto script_path = temp.root / "scripts/bootstrap.lua";
    const auto script_original = read(script_path);
    auto scripts_host = ProjectSession::open(temp.root, error);
    require(scripts_host && scripts_host->validate_clean_project().cache_hit,
            "A restored clean generation can be reimported");
    write(script_path, script_original + "\nText.tr(dynamic)\n");
    const auto scripts = scripts_host->validate_clean_project();
    require(!scripts.snapshot.valid && scripts_host->validation_work().rechecked_records == 0 &&
                scripts_host->validation_work().retained_contributions > 0,
            "An imported Lua-only edit preserves unrelated YAML semantic contributions");
}

void clean_cache_offline_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    {
        auto extra = read(temp.root / "records/rooms/hall-pan.yaml");
        const auto pos = extra.find("id: hall-pan");
        require(pos != std::string::npos, "Offline fixture Room has expected identity");
        extra.replace(pos, std::string("id: hall-pan").size(), "id: hall-extra");
        write(temp.root / "records/rooms/hall-extra.yaml", extra);
    }
    std::string error;
    auto initial = ProjectSession::open(temp.root, error);
    require(initial && initial->validate_clean_project().snapshot.valid,
            "Offline fixture must publish an initially valid Project ledger");
    initial.reset();

    const auto exact_diagnostics = [](const RoomSessionSnapshot& result) {
        std::vector<std::string> values;
        for (const auto& issue : result.diagnostics)
            values.push_back(issue.path + "|" + issue.code + "|" + issue.message + "|" +
                             issue.severity + "|" + issue.source_path + "|" +
                             std::to_string(issue.line.value_or(0)) + "|" +
                             std::to_string(issue.column.value_or(0)));
        return values;
    };
    const auto certify_fresh = [&temp, &error, &exact_diagnostics](
                                   const RoomSessionSnapshot& restored, std::string_view phase) {
        auto fresh = ProjectSession::open(temp.root, error);
        require(fresh != nullptr, "Cold comparison must admit the physical Project");
        const auto actual = fresh->validate_project();
        if (restored.valid != actual.valid ||
            exact_diagnostics(restored) != exact_diagnostics(actual)) {
            std::cerr << "Offline parity mismatch: " << phase << " restored=" << restored.valid
                      << " fresh=" << actual.valid << "\n";
            for (const auto& issue : exact_diagnostics(restored))
                std::cerr << "  restored: " << issue << '\n';
            for (const auto& issue : exact_diagnostics(actual))
                std::cerr << "  fresh: " << issue << '\n';
        }
        require(restored.valid == actual.valid &&
                    exact_diagnostics(restored) == exact_diagnostics(actual),
                "Offline restored validation must exactly match uncached ordered diagnostics");
        if (phase == "renamed") {
            // The earlier Windows USN monitor could lose its proof while
            // comparing an invalid post-rename Project. A complete, stable
            // reobservation must retain the same error locations and ordering.
            fresh->source_watch_coverage_lost();
            const auto recovered = fresh->validate_project();
            require(recovered.valid == restored.valid &&
                        exact_diagnostics(recovered) == exact_diagnostics(restored),
                    "Recovered physical watcher preserves offline rename diagnostic parity");
        }
    };
    constexpr std::array changed_records{"records/rooms/hall.yaml", "records/rooms/hall-pan.yaml",
                                         "records/rooms/hall-extra.yaml"};
    for (const auto* relative : changed_records) {
        const auto path = temp.root / relative;
        auto source = read(path);
        const auto start = source.find("label: ");
        require(start != std::string::npos, "Offline fixture record has a label");
        source.replace(start, source.find('\n', start) - start,
                       "label: Offline changed " + std::string(relative));
        write(path, source);
    }
    auto restarted = ProjectSession::open(temp.root, error);
    require(restarted != nullptr, "Offline changed Project must reopen");
    const auto changed = restarted->validate_clean_project();
    require(!changed.cache_hit && changed.snapshot.valid &&
                restarted->validation_work().rechecked_records == changed_records.size() &&
                restarted->validation_work().retained_records >= 10 &&
                restarted->validation_work().rechecked_contributions < 15 &&
                restarted->validation_work().global_stage_reuses == 1 &&
                restarted->validation_work().global_stage_executions == 0,
            "Three offline edits must retain unrelated parsed records and stages: " +
                std::to_string(restarted->validation_work().rechecked_records) + " rechecked, " +
                std::to_string(restarted->validation_work().retained_records) + " retained, " +
                std::to_string(restarted->validation_work().rechecked_contributions) +
                " contributions, global reuses=" +
                std::to_string(restarted->validation_work().global_stage_reuses) +
                ", global runs=" +
                std::to_string(restarted->validation_work().global_stage_executions) +
                ", valid=" + std::to_string(changed.snapshot.valid));
    certify_fresh(changed.snapshot, "changed");
    restarted.reset();

    // Adding and removing directory members must not leave references to an
    // earlier generation's owner inventory, even without a watcher delta.
    const auto source_path = temp.root / "records/rooms/hall-pan.yaml";
    const auto removed = read(source_path);
    std::filesystem::remove(source_path);
    auto deleted = ProjectSession::open(temp.root, error);
    require(deleted != nullptr, "Deleted-member Project must reopen");
    const auto after_delete = deleted->validate_clean_project();
    require(!after_delete.cache_hit && deleted->validation_work().retained_records >= 10,
            "Offline member deletion must preserve unrelated contributors");
    certify_fresh(after_delete.snapshot, "deleted");
    deleted.reset();
    write(source_path, removed);
    auto added = ProjectSession::open(temp.root, error);
    require(added != nullptr, "Restored-member Project must reopen");
    const auto after_add = added->validate_clean_project();
    require(!after_add.cache_hit && added->validation_work().retained_records >= 10,
            "Offline member addition must preserve unrelated contributors");
    certify_fresh(after_add.snapshot, "added");
    added.reset();

    // A rename is a removal and an addition, not an in-place source edit.
    // References to the old identity must become unresolved until that
    // identity returns, while all unrelated ledger contributors remain usable.
    const auto renamed_path = temp.root / "records/rooms/offline-hall-pan.yaml";
    auto renamed_source = removed;
    const auto old_id = renamed_source.find("id: hall-pan");
    require(old_id != std::string::npos, "Rename fixture must expose the old identity");
    renamed_source.replace(old_id, std::string("id: hall-pan").size(), "id: offline-hall-pan");
    std::filesystem::remove(source_path);
    write(renamed_path, renamed_source);
    auto renamed = ProjectSession::open(temp.root, error);
    require(renamed != nullptr, "Renamed Project can reopen");
    const auto after_rename = renamed->validate_clean_project();
    require(!after_rename.cache_hit && !after_rename.snapshot.valid &&
                renamed->validation_work().retained_records >= 10,
            "Offline rename must invalidate old references but preserve unrelated contributors");
    certify_fresh(after_rename.snapshot, "renamed");
    renamed.reset();
    std::filesystem::remove(renamed_path);
    write(source_path, removed);
    auto resolved = ProjectSession::open(temp.root, error);
    require(resolved != nullptr, "Resolved Project can reopen");
    const auto after_resolve = resolved->validate_clean_project();
    require(!after_resolve.cache_hit && after_resolve.snapshot.valid &&
                resolved->validation_work().retained_records >= 10,
            "Restoring a missing reference must incrementally revoke previous invalid diagnostics" +
                std::string(" (cacheHit=") + std::to_string(after_resolve.cache_hit) +
                ", valid=" + std::to_string(after_resolve.snapshot.valid) +
                ", retained=" + std::to_string(resolved->validation_work().retained_records) + ")");
    certify_fresh(after_resolve.snapshot, "resolved");
    resolved.reset();

    // An invalid result may have no safely restorable contributor bundle.
    // Its deterministic diagnostics are reusable only while *all* source
    // identities are unchanged; an unrelated offline edit must revalidate.
    const auto invalid_path = temp.root / "records/stages/layered.yaml";
    const auto original = read(invalid_path);
    auto invalid_bytes = original;
    const auto width = invalid_bytes.find("referenceSize: [1920, 1080]");
    require(width != std::string::npos, "Offline invalid fixture has presentation width");
    invalid_bytes.replace(width, std::string("referenceSize: [1920, 1080]").size(),
                          "referenceSize: [-1, 1080]");
    write(invalid_path, invalid_bytes);
    auto invalid = ProjectSession::open(temp.root, error);
    require(invalid != nullptr, "Invalid schema can be admitted for validation");
    const auto invalid_result = invalid->validate_clean_project();
    require(!invalid_result.cache_hit && !invalid_result.snapshot.valid,
            "Offline invalid schema must revalidate and reject its changed generation");
    certify_fresh(invalid_result.snapshot, "invalid");
    invalid.reset();
    auto exact_invalid = ProjectSession::open(temp.root, error);
    require(exact_invalid && exact_invalid->validate_clean_project().cache_hit,
            "Unchanged deterministic invalid diagnostics may be restored exactly");
    exact_invalid.reset();
    const auto other_path = temp.root / "records/rooms/hall-pan.yaml";
    write(other_path, read(other_path) + "\n# unrelated offline edit\n");
    auto changed_invalid = ProjectSession::open(temp.root, error);
    require(changed_invalid != nullptr, "Offline edited invalid Project can reopen");
    const auto changed_invalid_result = changed_invalid->validate_clean_project();
    require(!changed_invalid_result.cache_hit && !changed_invalid_result.snapshot.valid,
            "A changed source must never return an old invalid result cache hit");
    certify_fresh(changed_invalid_result.snapshot, "changed-invalid");
}

void repairable_records_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    const std::string path = "records/rooms/unrelated.yaml";
    const auto absolute = temp.root / path;
    const auto original = read(absolute);
    const auto malformed =
        std::string("# keep original bytes\nid: unrelated\n") + "broken: [\n# cannot parse yet\n";
    write(absolute, malformed);
    std::string error;
    require(!ProjectSession::open(temp.root, error),
            "Strict CLI Project admission rejects a malformed record");
    auto editor = ProjectSession::open_editor(temp.root, error);
    require(editor != nullptr && read(absolute) == malformed,
            "Editor admits a malformed record without rewriting original bytes: " + error);
    const auto invalid = editor->validate_project();
    require(!invalid.valid && std::any_of(invalid.diagnostics.begin(), invalid.diagnostics.end(),
                                          [&](const auto& diagnostic) {
                                              return diagnostic.source_path == path &&
                                                     diagnostic.severity == "error" &&
                                                     diagnostic.line.has_value();
                                          }),
            "Malformed record diagnostics retain owner and source coordinates");
    const auto editor_view =
        editor->prepare_complete_working(editor->working_revision(), "", false, false, true);
    require(editor_view.accepted && !editor_view.complete_project_json.empty() &&
                !Json::parse(editor_view.complete_project_json).at("rooms").contains("unrelated") &&
                !editor->prepare_complete_working(editor->working_revision()).accepted,
            "Editor projection omits invalid record while runtime admission remains strict");
    const auto unsafe_structured_edit = editor->patch(
        editor->working_revision(),
        {{RoomPatch::Operation::Replace, "/rooms/unrelated/label", "\"Not normalized\""}});
    require(!unsafe_structured_edit.accepted && read(absolute) == malformed,
            "Unparseable source cannot enter structured field editing");

    const auto sibling = std::string("records/rooms/start.yaml");
    const auto sibling_before = read(temp.root / sibling);
    auto inspected = editor->inspect_record("rooms/start");
    require(inspected.accepted, "Unrelated record remains structurally editable");
    const auto modified = editor->patch(
        editor->working_revision(),
        {{RoomPatch::Operation::Replace, "/rooms/start/label", "\"Independent edit\""}});
    require(modified.accepted, "Unrelated edit must not depend on malformed sibling");
    const auto saved_sibling = editor->save_owners(editor->working_revision(), {"rooms/start"},
                                                   false, TransactionDecision::KeepComments);
    require(saved_sibling.accepted && read(temp.root / sibling) != sibling_before &&
                read(absolute) == malformed,
            "Scoped Save preserves malformed sibling bytes and commits valid owner");

    const std::string still_invalid = malformed + "# raw edit remains malformed\n";
    const auto staged = editor->stage_text_source(editor->working_revision(), path, still_invalid,
                                                  exact_source_revision(malformed));
    require(staged.accepted && read(absolute) == malformed,
            "Native raw stage preserves physical YAML until Save");
    const auto saved = editor->save_text_sources(editor->working_revision(), {path},
                                                 {{path, exact_source_revision(malformed)}});
    require(saved.accepted && read(absolute) == still_invalid,
            "Raw source Save must commit exact malformed YAML bytes without normalization");
    const auto persisted_invalid = editor->validate_project();
    require(!persisted_invalid.valid && std::any_of(persisted_invalid.diagnostics.begin(),
                                                    persisted_invalid.diagnostics.end(),
                                                    [&](const auto& diagnostic) {
                                                        return diagnostic.source_path == path &&
                                                               diagnostic.severity == "error";
                                                    }),
            "Saved still-invalid YAML retains attributable diagnostics, not runtime readiness");

    // An external edit between staging and Save must not be overwritten.
    const auto staged_repair = editor->stage_text_source(editor->working_revision(), path, original,
                                                         exact_source_revision(still_invalid));
    require(staged_repair.accepted, "Raw repair can stage valid replacement source");
    const auto changed_on_disk = still_invalid + "# disk changed externally\n";
    write(absolute, changed_on_disk);
    const auto unknown = editor->stage_text_source(
        editor->working_revision(), "records/rooms/unknown.yaml", original, "absent");
    require(!unknown.accepted, "An unadmitted raw owner cannot acquire a source Save capability");
    const auto conflicted = editor->save_text_sources(
        editor->working_revision(), {path}, {{path, exact_source_revision(still_invalid)}});
    require(!conflicted.accepted && read(absolute) == changed_on_disk,
            "Stale raw Save refuses to overwrite externally changed invalid source");
    std::filesystem::remove(absolute);
    const auto missing = editor->stage_text_source(editor->working_revision(), path, original,
                                                   exact_source_revision(changed_on_disk));
    require(!missing.accepted,
            "Deleted raw owner must reject new edits without escaping the native result boundary");
    write(absolute, changed_on_disk);
    editor.reset();

    auto reopened = ProjectSession::open_editor(temp.root, error);
    require(reopened != nullptr && read(absolute) == changed_on_disk,
            "Invalid source reopens with untouched exact bytes");
    const auto repaired = reopened->stage_text_source(reopened->working_revision(), path, original,
                                                      exact_source_revision(changed_on_disk));
    require(repaired.accepted, "Reopened invalid source can be repaired as raw text");
    const auto committed = reopened->save_text_sources(
        reopened->working_revision(), {path}, {{path, exact_source_revision(changed_on_disk)}});
    require(committed.accepted && read(absolute) == original,
            "Raw Save preserves the valid exact replacement source");
    reopened.reset();
    auto strict = ProjectSession::open(temp.root, error);
    require(strict && strict->validate_project().valid,
            "Repaired Project returns to strict native runtime admission");
    strict.reset();

    // Schema-invalid but syntactically well-formed records use the same raw
    // repair path, not an unsafe structured normalization fallback.
    auto schema_invalid = original;
    const auto label = schema_invalid.find("label: Unrelated Room");
    require(label != std::string::npos, "Fixture must expose a typed Room label");
    schema_invalid.replace(label, std::strlen("label: Unrelated Room"), "label: []");
    write(absolute, schema_invalid);
    auto semantic_editor = ProjectSession::open_editor(temp.root, error);
    require(semantic_editor && !semantic_editor->validate_project().valid,
            "Editor admits syntactically valid but semantically invalid record");
    const auto semantic_view = semantic_editor->prepare_complete_working(
        semantic_editor->working_revision(), "", false, false, true);
    require(semantic_view.accepted &&
                !Json::parse(semantic_view.complete_project_json).at("rooms").contains("unrelated"),
            "Schema-invalid record is not exposed as a structured Room");
    const auto semantic_stage = semantic_editor->stage_text_source(
        semantic_editor->working_revision(), path, original, exact_source_revision(schema_invalid));
    require(semantic_stage.accepted, "Schema-invalid Room permits native raw repair");
    const auto semantic_save =
        semantic_editor->save_text_sources(semantic_editor->working_revision(), {path},
                                           {{path, exact_source_revision(schema_invalid)}});
    require(semantic_save.accepted && read(absolute) == original,
            "Schema-invalid Room repairs without lossy source normalization");
    semantic_editor.reset();
    strict = ProjectSession::open(temp.root, error);
    require(strict && strict->validate_project().valid,
            "Schema-invalid Room is valid for runtime after exact raw repair");
}

void invalid_manifest_roundtrip(const std::filesystem::path& fixture)
{
    TemporaryProject temp(fixture);
    std::string error;
    auto warm = ProjectSession::open(temp.root, error);
    require(warm != nullptr, "Cannot open valid manifest fixture: " + error);
    require(warm->validate_project().valid, "Baseline manifest is valid");
    const auto path = temp.root / "project.yaml";
    const auto original = read(path);
    for (const auto& replacement : {"name: []", "name: ["}) {
        auto invalid = original;
        const auto offset = invalid.find("name: ");
        require(offset != std::string::npos, "Fixture manifest must have project name");
        invalid.replace(offset, invalid.find('\n', offset) - offset, replacement);
        write(path, invalid);
        std::string admission_error;
        require(!ProjectSession::open(temp.root, admission_error),
                "Malformed Project manifest must reject mutable admission without throwing");
        require(admission_error.starts_with(replacement == std::string_view("name: [")
                                                ? "Invalid Project manifest YAML:"
                                                : "Project manifest invalid:"),
                "Native admission must retain a specific invalid-Project explanation");
        const auto validated = warm->validate_project();
        require(!validated.valid, "Invalid physical manifest must fail warm validation");
        auto cold = ProjectSession::validate_cold_project(temp.root, error);
        require(cold && !cold->valid && !cold->diagnostics.empty(),
                "Invalid manifest must be diagnosable without mutable admission");
        const auto signature = [](const RoomSessionSnapshot& snapshot) {
            std::multiset<std::string> values;
            for (const auto& issue : snapshot.diagnostics)
                values.insert(issue.code + "|" + issue.path + "|" + issue.severity + "|" +
                              issue.source_path);
            return values;
        };
        if (signature(validated) != signature(*cold)) {
            for (const auto& item : signature(validated))
                std::cerr << "Warm manifest diagnostic: " << item << '\n';
            for (const auto& item : signature(*cold))
                std::cerr << "Cold manifest diagnostic: " << item << '\n';
        }
        require(signature(validated) == signature(*cold),
                "Cold and warm invalid manifest diagnostics have identical source navigation");
        write(path, original);
        require(warm->validate_project().valid, "Restored manifest becomes valid again");
    }
}
} // namespace

int main(int argc, char** argv)
{
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--working-generation") {
            working_generation_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--working-generation-feature-lab") {
            working_generation_roundtrip(argv[2], true);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--text-stage-matrix") {
            TemporaryProject temp(argv[2]);
            std::string error;
            auto project = ProjectSession::open(temp.root, error);
            require(project && project->validate_project().valid,
                    "Text stage matrix requires a valid initial Project: " + error);
            const auto verify_stages = [&](std::string_view context) {
                const auto& work = project->validation_work();
                std::string fallbacks;
                for (const auto& reason : work.semantic_fallback_reasons)
                    fallbacks += reason + ";";
                require(work.rechecked_records == 0 && work.global_stage_executions == 0 &&
                            work.global_stage_reuses == 1 && work.localization_rebuilds == 0,
                        std::string(context) + " should reuse global and localization stages: " +
                            std::to_string(work.rechecked_records) + "/" +
                            std::to_string(work.global_stage_executions) + "/" +
                            std::to_string(work.global_stage_reuses) + "/" +
                            std::to_string(work.localization_rebuilds) + " " + fallbacks);
            };
            const auto rml_path = std::string("records/layouts/notice-board/layout.rml");
            const auto original_rml = read(temp.root / rml_path);
            write(temp.root / rml_path,
                  "<rml><head><link type=\"text/rcss\" "
                  "href=\"project:/assets/ui/missing-from-layout.rcss\"/></head><body/></rml>");
            const auto missing_link = project->validate_project();
            verify_stages("Saved RML link change");
            require(std::any_of(missing_link.diagnostics.begin(), missing_link.diagnostics.end(),
                                [](const auto& issue) {
                                    return issue.code ==
                                           "authoring.rml.external_stylesheet_unresolved";
                                }),
                    "Changed RML link must produce source-specific warning");
            write(temp.root / rml_path, original_rml);
            require(project->validate_project().valid, "Restored RML link is valid");
            verify_stages("Repaired RML link");
            const auto lua_path = std::string("scripts/notice-board.lua");
            const auto original_lua = read(temp.root / lua_path);
            write(temp.root / lua_path, original_lua + "\nlocal text_only_probe = 1\n");
            require(project->validate_project().valid, "Lua body-only edit remains valid");
            verify_stages("Saved Lua body change");
            write(temp.root / lua_path, original_lua + "\nText.msg('missing.text-stage-key')\n");
            const auto invalid_lua = project->validate_project();
            verify_stages("Saved Lua Message reference change");
            require(
                !invalid_lua.valid &&
                    std::any_of(invalid_lua.diagnostics.begin(), invalid_lua.diagnostics.end(),
                                [&](const auto& issue) {
                                    return issue.code ==
                                               "authoring.localization.lua_named_message_missing" &&
                                           issue.source_path == lua_path;
                                }),
                "New Lua Message reference updates only text-source diagnostics");
            write(temp.root / lua_path, original_lua);
            require(project->validate_project().valid, "Repaired Lua message reference is valid");
            verify_stages("Repaired Lua Message reference");
            const auto rcss_path = std::string("records/layouts/notice-board/layout.rcss");
            const auto original_css = read(temp.root / rcss_path);
            const auto rml_revision = project->source_analyses().at(rml_path).source_revision;
            write(temp.root / rcss_path, original_css + "\n/* stylesheet-only saved edit */\n");
            ValidationWorkCounters changed_css_work;
            RoomSessionSnapshot edited_css;
            {
                ScopedValidationWork measured(changed_css_work);
                edited_css = project->validate_project();
            }
            require(edited_css.valid && changed_css_work.get<WorkCounter::ParsedRml>() == 0 &&
                        project->source_analyses().at(rml_path).source_revision == rml_revision,
                    "RCSS edits never reparse or replace unchanged parent RML analysis");
            verify_stages("Saved RCSS content change");
            write(temp.root / rcss_path, original_css);
            require(project->validate_project().valid, "Repaired RCSS remains valid");
            verify_stages("Repaired RCSS content");
            std::filesystem::remove(temp.root / rcss_path);
            const auto missing_css = project->validate_project();
            const auto removed_work = project->validation_work();
            require(removed_work.rechecked_records == 0 &&
                        removed_work.localization_rebuilds == 0 &&
                        removed_work.global_stage_executions == 1,
                    "Missing RCSS rechecks validity-dependent global semantics, not YAML or i18n");
            require(!missing_css.valid &&
                        std::any_of(missing_css.diagnostics.begin(), missing_css.diagnostics.end(),
                                    [&](const auto& issue) {
                                        return issue.code ==
                                                   "authoring.lua.external_source_unresolved" &&
                                               issue.source_path == rcss_path;
                                    }),
                    "Missing declared stylesheet source updates its own diagnostic");
            write(temp.root / rcss_path, original_css);
            require(project->validate_project().valid, "Recreated RCSS source is admitted");
            require(project->validation_work().rechecked_records == 0 &&
                        project->validation_work().global_stage_executions == 1 &&
                        project->validation_work().localization_rebuilds == 0,
                    "Recreated RCSS rechecks changed input validity, not unchanged records");
            std::cout << "Text source stage matrix passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--cache-writer-probe") {
            std::string error;
            auto session = ProjectSession::open(argv[2], error);
            require(session != nullptr, "Cannot admit cache writer probe: " + error);
            session->enable_resident_cache_maintenance();
            std::size_t stage_builds = 0;
            const auto report = [&](bool validated = false, bool valid = false,
                                    bool cache_hit = false,
                                    std::optional<bool> deferred_proven = std::nullopt) {
                Json result = Json::object();
                result["writer"] = session->owns_clean_cache_lease();
                result["validated"] = validated;
                result["valid"] = valid;
                result["cacheHit"] = cache_hit;
                result["stageBuilds"] = stage_builds;
                if (deferred_proven)
                    result["deferredProven"] = *deferred_proven;
                std::cout << result.to_string() << std::endl;
            };
            report();
            std::string command;
            while (std::getline(std::cin, command)) {
                if (command == "tick") {
                    session->maintain_clean_cache();
                    report();
                } else if (command == "observe") {
                    (void)session->observe_sources();
                    report();
                } else if (command == "lose-coverage") {
                    // Reproduce a Windows USN journal recovery even on Linux.
                    // The pending, exact-byte-bound stage evidence must survive
                    // an unchanged full physical scan, not be silently dropped.
                    session->source_watch_coverage_lost();
                    report();
                } else if (command == "validate") {
                    const auto result = session->validate_clean_project();
                    report(true, result.snapshot.valid, result.cache_hit);
                } else if (command == "validate-deferred") {
                    const auto result = session->validate_clean_project(false, true);
                    require(result.snapshot.valid, "Probe takeover validation must be valid");
                    if (!result.deferred_exact_revisions) {
                        // A Windows USN/FSEvents watcher recovery can require
                        // a full rescan. That validation is valid, but must
                        // not publish until a subsequent stable observation
                        // proves the generation. Expose the temporary miss so
                        // the process-level test can bound recovery.
                        report(true, true, result.cache_hit, false);
                        continue;
                    }
                    const bool accepted = session->publish_deferred_clean_validation(
                        result, *result.deferred_exact_revisions, "null", [&stage_builds] {
                            ++stage_builds;
                            return std::string{"{\"testStage\":\"certified\"}"};
                        });
                    require(accepted, "Probe must accept its own exact generation");
                    report(true, true, result.cache_hit, true);
                } else if (command == "validate-deferred-without-stages") {
                    // A semantic-only validation of the exact same physical
                    // generation must not erase a prior deferred external
                    // stage builder. Simulate a caller without stage inputs.
                    const auto result = session->validate_clean_project(false, true);
                    require(result.snapshot.valid && result.deferred_exact_revisions,
                            "Semantic-only probe must pin the same valid Project generation");
                    const bool accepted = session->publish_deferred_clean_validation(
                        result, *result.deferred_exact_revisions);
                    require(accepted, "Semantic-only probe must accept unchanged source evidence");
                    report(true, true, result.cache_hit, true);
                } else if (command == "dirty") {
                    const auto result = session->patch(
                        session->snapshot().working_revision,
                        {{RoomPatch::Operation::Replace, "/rooms/start/label", "\"Unsaved\""}});
                    require(result.accepted, "Cache probe must support a private unsaved edit");
                    report();
                } else if (command == "close") {
                    session.reset();
                    std::cout << "{}" << std::endl;
                    return 0;
                } else {
                    throw std::runtime_error("Unsupported cache writer probe command.");
                }
            }
            return 0;
        }
        // One native process certifies the entire physical record corpus. The
        // differential driver still compares every record independently, but
        // no longer pays for hundreds of instrumented process startups.
        if (argc >= 3 && std::string_view(argv[1]) == "--normalized-records") {
            constexpr std::array families{
                "archetypes",   "scripts",       "assets",     "animations",    "materials",
                "rooms",        "maps",          "characters", "interactables", "verbs",
                "interactions", "dialogues",     "scenes",     "tests",         "stages",
                "compositions", "motion-tracks", "layouts",    "variables"};
            Json result = Json::object();
            const auto root = std::filesystem::path(argv[2]);
            for (int i = 3; i < argc; ++i)
                require(std::find_if(families.begin(), families.end(),
                                     [&](const char* name) {
                                         return name == std::string_view(argv[i]);
                                     }) != families.end(),
                        "Unsupported normalization family");
            for (const auto* family : families) {
                if (argc > 3 && std::find_if(argv + 3, argv + argc, [&](const char* selected) {
                                    return std::string_view(selected) == family;
                                }) == argv + argc)
                    continue;
                const auto directory = root / "records" / family;
                if (!std::filesystem::exists(directory))
                    continue;
                for (const auto& file : std::filesystem::directory_iterator(directory)) {
                    const bool layout = std::string_view(family) == "layouts";
                    if (layout ? !file.is_directory() ||
                                     !std::filesystem::is_regular_file(file.path() / "layout.yaml")
                               : !file.is_regular_file() || file.path().extension() != ".yaml")
                        continue;
                    const auto id =
                        layout ? file.path().filename().string() : file.path().stem().string();
                    std::string error;
                    auto record = RoomSession::open_record(root, family, id, error);
                    if (!record)
                        throw std::runtime_error("Cannot open native " + std::string(family) + "/" +
                                                 id + ": " + error);
                    const auto normalized = record->snapshot();
                    if (!normalized.valid || normalized.normalized_json.empty())
                        throw std::runtime_error("Native record failed normalization: " +
                                                 std::string(family) + "/" + id);
                    result[std::string(family) + "/" + id] =
                        Json::parse(normalized.normalized_json);
                }
            }
            std::cout << result.to_string() << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--profile-cold-validation") {
            const auto start = std::chrono::steady_clock::now();
            std::string error;
            auto project = ProjectSession::open(argv[2], error);
            require(project != nullptr, "Project admission failed: " + error);
            const auto opened = std::chrono::steady_clock::now();
            const auto validation = project->validate_project();
            const auto validated = std::chrono::steady_clock::now();
            const auto milliseconds = [](auto duration) {
                return std::chrono::duration<double, std::milli>(duration).count();
            };
            Json result = Json::object();
            result["openMs"] = milliseconds(opened - start);
            result["validateMs"] = milliseconds(validated - opened);
            result["totalMs"] = milliseconds(validated - start);
            result["valid"] = validation.valid;
            result["diagnosticCount"] = validation.diagnostics.size();
            result["recheckedRecords"] = project->validation_work().rechecked_records;
            std::cout << result.to_string() << '\n';
            return validation.valid ? 0 : 1;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--structural-only") {
            structural_record_roundtrip(argv[2]);
            std::cout << "Native structural transaction certification passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--presentation-edit") {
            presentation_edit_roundtrip(argv[2]);
            settings_fallback_scoped_save(argv[2]);
            std::cout << "Native Room presentation edit certification passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--single-file-save") {
            single_file_save_intent_roundtrip(argv[2]);
            std::cout << "Explicit single-file and one-target journaled Save certified.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--path-precise-mutations") {
            path_precise_manifest_mutations(argv[2]);
            std::cout << "Native typed path-precise mutation certification passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--patch-publication") {
            patch_publication_differential(argv[2]);
            std::cout << "Source-proven Patch publication differential passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--stage-viewport-edit") {
            stage_viewport_edit_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--path-precise-room") {
            path_precise_room_mutations(argv[2]);
            std::cout << "Native typed path-precise Room certification passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--profile-presentation-edit") {
            std::cout << profile_presentation_edit(argv[2]).to_string() << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--profile-unsaved-room-patches") {
            std::cout << profile_unsaved_room_patches(argv[2]).to_string() << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--profile-unsaved-room-patches-17") {
            std::cout << profile_unsaved_room_patches(argv[2], 16).to_string() << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--profile-unsaved-patch-matrix") {
            std::cout << profile_unsaved_patch_matrix(argv[2], 0).to_string() << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--profile-unsaved-patch-matrix-17") {
            std::cout << profile_unsaved_patch_matrix(argv[2], 16).to_string() << '\n';
            return 0;
        }
        if (argc == 2 && (std::string_view(argv[1]) == "--validate" ||
                          std::string_view(argv[1]) == "--validate-traits" ||
                          std::string_view(argv[1]) == "--validate-editor")) {
            const std::string source{std::istreambuf_iterator<char>{std::cin},
                                     std::istreambuf_iterator<char>{}};
            const auto decoded = open_yaml_source(source);
            const auto contract =
                std::string_view(argv[1]) == "--validate-traits"   ? "WorkspaceTraitDeclarations"
                : std::string_view(argv[1]) == "--validate-editor" ? "WorkspaceTrackedEditor"
                                                                   : "WorkspaceManifest";
            const auto result = decoded.accepted
                                    ? validate_yaml_source(contract, decoded.source_json)
                                    : ValidationResult{};
            Json response = Json::object();
            response.insert_or_assign("valid", result.accepted);
            if (result.accepted)
                response.insert_or_assign("nativeNormalized", Json::parse(result.effective_json));
            Json diagnostics = Json::array();
            for (const auto& diagnostic : result.diagnostics) {
                Json entry = Json::object();
                entry.insert_or_assign("path", diagnostic.path);
                entry.insert_or_assign("code", diagnostic.code);
                diagnostics.push_back(std::move(entry));
            }
            if (!decoded.accepted) {
                Json entry = Json::object();
                entry.insert_or_assign("path", "");
                entry.insert_or_assign("code", "source.yaml");
                diagnostics.push_back(std::move(entry));
            }
            response.insert_or_assign("diagnostics", std::move(diagnostics));
            std::cout << response.to_string() << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--roundtrip") {
            std::cout << roundtrip(argv[2], false).to_string() << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--traits-editor") {
            traits_editor_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--source-analysis") {
            source_analysis_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--project-validation") {
            project_validation_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--typed-reference-invalidation") {
            typed_reference_invalidation_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--dependency-mutation-graph") {
            dependency_mutation_graph_certification();
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--source-watcher-races") {
            source_watcher_races(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--clean-cache-alias") {
            clean_cache_alias_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--missing-record-inspection") {
            missing_record_inspection_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--malformed-sibling-scoped-read") {
            malformed_sibling_scoped_read_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--clean-cache-recovery") {
            clean_cache_recovery_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--clean-cache-correctness") {
            clean_cache_correctness_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--clean-cache-offline") {
            clean_cache_offline_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--invalid-manifest") {
            invalid_manifest_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--repairable-records") {
            repairable_records_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 5 && std::string_view(argv[1]) == "--normalized-record") {
            std::string error;
            auto record = RoomSession::open_record(argv[2], argv[3], argv[4], error);
            if (!record)
                throw std::runtime_error("Cannot open native record: " + error);
            const auto value = record->snapshot();
            if (!value.valid || value.normalized_json.empty())
                throw std::runtime_error(
                    "Native record failed normalization: " + std::string(argv[3]) + "/" + argv[4]);
            std::cout << value.normalized_json << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--working-preparation") {
            working_preparation_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--typography") {
            typography_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--structural-records") {
            structural_record_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--properties") {
            property_semantics_roundtrip(argv[2]);
            return 0;
        }
        if (argc == 2) {
            // source_analysis_roundtrip and structural_record_roundtrip are
            // owned by their dedicated CTest registrations
            // (native_authoring_source_analysis and
            // native_authoring_structural_records).
            roundtrip(argv[1], true);
            traits_editor_roundtrip(argv[1]);
            property_semantics_roundtrip(argv[1]);
            return 0;
        }
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "Project certification failed: " << e.what() << '\n';
        return 1;
    }
}
