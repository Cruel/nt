#include "tooling_native_c.h"
#include "tooling_native.hpp"
#include "tooling_native_project_sync.hpp"
#include "../project_authoring/localization_semantics.hpp"
#include "../project_authoring/room_session.hpp"
#include "../project_authoring/source_authority.hpp"
#include "../project_authoring/yaml_codec.hpp"

#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/json_access.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace {
using Json = jsoncons::json;

void require(bool condition, std::string_view message)
{
    if (!condition)
        throw std::runtime_error(std::string(message));
}

std::string independent_sha256(std::string_view bytes)
{
    return "sha256:" +
           noveltea::core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

std::string read(const std::filesystem::path& file)
{
    std::ifstream input(file, std::ios::binary);
    require(static_cast<bool>(input), "Certification file cannot be read.");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void write(const std::filesystem::path& file, std::string_view bytes)
{
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    require(static_cast<bool>(output), "Certification file cannot be written.");
}

Json command(const Json& request)
{
    const auto serialized = noveltea::core::json_access::dump(request);
    // One call only: a sized-probe retry could execute a transaction twice.
    std::vector<std::uint8_t> response(8 * 1024 * 1024);
    const auto size = noveltea_tooling_native_project_commands_json(
        reinterpret_cast<const std::uint8_t*>(serialized.data()), serialized.size(),
        response.data(), response.size());
    require(size < response.size(), "Certification response buffer too small.");
    return noveltea::core::json_access::parse(std::string_view(reinterpret_cast<const char*>(response.data()), static_cast<std::size_t>(size))).value();
}

Json disk_validate(const Json& request)
{
    const auto serialized = noveltea::core::json_access::dump(request);
    std::vector<std::uint8_t> response(8 * 1024 * 1024);
    const auto size = noveltea_tooling_native_disk_project_validation_json(
        reinterpret_cast<const std::uint8_t*>(serialized.data()), serialized.size(),
        response.data(), response.size());
    require(size < response.size(), "Windows disk-validation response buffer too small.");
    return noveltea::core::json_access::parse(std::string_view(reinterpret_cast<const char*>(response.data()), static_cast<std::size_t>(size))).value();
}

void certify_owner_session_reuse()
{
    struct CreatedProject {
        std::filesystem::path root;
        ~CreatedProject()
        {
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        }
    } fixture{std::filesystem::temp_directory_path() /
              ("noveltea-native-owner-cert-" +
               std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))};
    const auto created = command(jsoncons::json::object({{"action", "project-create"},
                                  {"projectRoot", fixture.root.string()},
                                  {"name", "Native Cache"}}));
    require(noveltea::core::json_access::value_or(created, "ok", false), "Native owner fixture creation succeeds.");
    const auto initial_validation = disk_validate(jsoncons::json::object({{"projectRoot", fixture.root.string()}}));
    require(noveltea::core::json_access::value_or(initial_validation, "ok", false) && noveltea::core::json_access::value_or(initial_validation, "valid", false) &&
                initial_validation.contains("sourceGeneration"),
            "Clean native Project validation publishes generation proof.");
    const auto& cold_work = initial_validation.at("work").at("endToEnd");
    require(cold_work.at("sourceCaptures").as<std::size_t>() > 0 &&
                cold_work.at("directoryEnumerations").as<std::size_t>() > 0 &&
                cold_work.at("fileByteReads").as<std::size_t>() > 0 &&
                cold_work.at("contentHashes").as<std::size_t>() > 0 &&
                cold_work.at("parsedYaml").as<std::size_t>() > 0,
            "Native CLI counters cover physical discovery, proof and YAML parsing.");
    const auto unchanged_validation = disk_validate(jsoncons::json::object({{"projectRoot", fixture.root.string()}}));
    const auto& unchanged_work = unchanged_validation.at("work").at("endToEnd");
    require(unchanged_validation.at("cliDiagnostics") == initial_validation.at("cliDiagnostics") &&
                unchanged_validation.at("work").at("recheckedRecords") == 0 &&
                unchanged_work.at("sourceCaptures").as<std::size_t>() > 0 &&
                unchanged_work.at("contentHashes").as<std::size_t>() > 0,
            "Unchanged native CLI work retains source observation and semantic reuse.");
#ifdef __linux__
    require(unchanged_work.at("sourceCaptures").as<std::size_t>() == 1 &&
                unchanged_work.at("directoryEnumerations").as<std::size_t>() == 0,
            "Warm public validation reuses one pinned source generation without repeated scans");
#endif
    const auto script_path = fixture.root / "scripts/bootstrap.lua";
    const auto saved_script = read(script_path);
    write(script_path, saved_script + "\n-- public native validation text-only edit\n");
    const auto script_validation = disk_validate(jsoncons::json::object({{"projectRoot", fixture.root.string()}}));
    const auto& script_work = script_validation.at("work");
    require(noveltea::core::json_access::value_or(script_validation, "valid", false) && script_work.at("recheckedRecords") == 0 &&
                script_work.at("globalStageExecutions") == 0 &&
                script_work.at("globalStageReuses") == 1 &&
                script_work.at("localizationRebuilds") == 0 &&
                script_validation.at("cliDiagnostics") == initial_validation.at("cliDiagnostics"),
            "Public saved Lua edit reuses semantic and localization stages and keeps diagnostics");
    write(script_path, saved_script);
    require(noveltea::core::json_access::value_or(disk_validate(jsoncons::json::object({{"projectRoot", fixture.root.string()}})), "valid", false),
            "Public Lua source repair preserves clean validation");
    const auto manifest_file = fixture.root / "project.yaml";
    const auto manifest_bytes = read(manifest_file);
    write(manifest_file, manifest_bytes + "\ninvalid: [\n");
    const auto malformed_validation = disk_validate(jsoncons::json::object({{"projectRoot", fixture.root.string()}}));
    require(malformed_validation.at("work").at("endToEnd").at("parsedYaml") > 0,
            "Invalid YAML still records physical parser work.");
    require(
        noveltea::core::json_access::value_or(malformed_validation, "ok", false) && !noveltea::core::json_access::value_or(malformed_validation, "valid", true) &&
            !malformed_validation.contains("sourceGeneration") &&
            !malformed_validation.at("cliDiagnostics").empty() &&
            malformed_validation.at("cliDiagnostics").at(0).at("code") ==
                "WORKSPACE_MANIFEST_INVALID",
        "Resident validation retains malformed YAML diagnostics without an uncertain generation: " +
            noveltea::core::json_access::dump(malformed_validation));
    write(manifest_file, manifest_bytes);
    const auto repaired_validation = disk_validate(jsoncons::json::object({{"projectRoot", fixture.root.string()}}));
    require(noveltea::core::json_access::value_or(repaired_validation, "ok", false) && noveltea::core::json_access::value_or(repaired_validation, "valid", false) &&
                repaired_validation.contains("sourceGeneration"),
            "Repair restores native disk validation and the verified source generation.");
    const Json inspect = Json::object({{"action", "entity-inspect"},
                       {"projectRoot", fixture.root.string()},
                       {"collection", "scripts"},
                       {"id", "bootstrap"}});
    const auto first = command(inspect);
    const auto second = command(inspect);
    require(noveltea::core::json_access::value_or(first, "ok", false) && noveltea::core::json_access::value_or(second, "ok", false) &&
                !noveltea::core::json_access::value_or(first, "nativeOwnerReused", true) && noveltea::core::json_access::value_or(second, "nativeOwnerReused", false),
            "The CLI command owner reuses its native Project session between requests.");
    auto missing = inspect;
    missing["collection"] = "rooms";
    missing["id"] = "missing";
    const auto absent = command(missing);
    require(!noveltea::core::json_access::value_or(absent, "ok", true) && noveltea::core::json_access::value_or(absent, "kind", std::string{}) == "not-found" &&
                noveltea::core::json_access::value_or(absent, "error", std::string{}) == "Record does not exist." &&
                noveltea::core::json_access::value_or(command(inspect), "ok", false),
            "Native missing-Record inspection must return a typed error without throwing, "
            "aborting or poisoning the next valid inspect.");
    const auto created_room = command(jsoncons::json::object({{"action", "entity-create"},
                                       {"projectRoot", fixture.root.string()},
                                       {"collection", "rooms"},
                                       {"id", "native-cache-room"},
                                       {"dryRun", false}}));
    require(noveltea::core::json_access::value_or(created_room, "ok", false), "Resident native Project creation commits.");
    const auto added = command(jsoncons::json::object({{"action", "entity-inspect"},
                                {"projectRoot", fixture.root.string()},
                                {"collection", "rooms"},
                                {"id", "native-cache-room"}}));
    // A disk writer discards the retained read session. The next read must open the
    // committed generation, never reuse the pre-mutation baseline.
    require(noveltea::core::json_access::value_or(added, "ok", false) && !noveltea::core::json_access::value_or(added, "nativeOwnerReused", true),
            "The native Project reopens after mutation and sees the newly committed record.");

    const auto scoped =
        command(jsoncons::json::object({{"action", "workspace-preflight"}, {"projectRoot", fixture.root.string()}}));
    require(noveltea::core::json_access::value_or(scoped, "ok", false), "Native workspace preflight admits Project identity.");
    const auto room = fixture.root / "records/rooms/native-cache-room.yaml";
    const auto room_bytes = read(room);
    const auto archetype = room_bytes.find("archetype: null");
    require(archetype != std::string::npos, "Native owner Room fixture has a sparse archetype.");
    auto invalid_dependency = room_bytes;
    invalid_dependency.replace(archetype, std::string("archetype: null").size(),
                               "archetype: absent-archetype");
    write(room, invalid_dependency);
    require(!noveltea::core::json_access::value_or(disk_validate(jsoncons::json::object({{"projectRoot", fixture.root.string()}})), "valid", true),
            "Fixture isolates a semantically invalid Room dependency.");
    const auto scoped_usages = command(jsoncons::json::object({{"action", "entity-usages"},
                                        {"projectRoot", fixture.root.string()},
                                        {"collection", "scripts"},
                                        {"id", "bootstrap"}}));
    require(noveltea::core::json_access::value_or(scoped_usages, "ok", false),
            "Semantic-invalid unrelated Room does not block certified native usages.");
    write(room, room_bytes);
    write(room, "invalid: [yaml\n");
    require(!noveltea::core::json_access::value_or(command(jsoncons::json::object({{"action", "entity-usages"},
                      {"projectRoot", fixture.root.string()},
                      {"collection", "scripts"},
                      {"id", "bootstrap"}}))
                 , "ok", false),
            "Unparseable record membership cannot yield an incomplete usages graph.");
    const auto narrow =
        command(jsoncons::json::object({{"action", "workspace-preflight"}, {"projectRoot", fixture.root.string()}}));
    require(noveltea::core::json_access::value_or(narrow, "ok", false), "Unrelated invalid records cannot block agent preflight.");
    require(noveltea::core::json_access::value_or(command(inspect), "ok", false),
            "Targeted native inspection ignores unrelated invalid records.");
    auto invalid_inspect = inspect;
    invalid_inspect["collection"] = "rooms";
    invalid_inspect["id"] = "native-cache-room";
    require(!noveltea::core::json_access::value_or(command(invalid_inspect), "ok", true),
            "Targeted native inspection blocks its required invalid record.");
    const auto profile_source = read(fixture.root / "project.yaml");
    const auto profiles = command(
        jsoncons::json::object({{"action", "platform-profiles-preparation"}, {"projectRoot", fixture.root.string()}}));
    require(noveltea::core::json_access::value_or(profiles, "ok", false) && profiles.at("exportSettings").at("profiles").empty(),
            "Native profiles preparation admits only identity and export domains.");
    const auto policies = noveltea::authoring::edit_yaml_source(
        profile_source,
        {{"/export/assetMemoryPolicies", noveltea::core::json_access::dump(Json::array({Json::object({{"id", "first"},
                                                       {"label", "ΟΣ"},
                                                       {"basePreset", "low"},
                                                       {"overrides", Json::object({{"warmGpuBytes", 9e9}})}}),
                                                      Json::object({{"id", "second"},
                                                       {"label", "ος"},
                                                       {"basePreset", "low"},
                                                       {"overrides", Json::object()}})})
                                             )}});
    require(policies.accepted, "Prepare scoped export policy fixture.");
    write(fixture.root / "project.yaml", policies.source);
    const auto invalid_policies = command(
        jsoncons::json::object({{"action", "platform-profiles-preparation"}, {"projectRoot", fixture.root.string()}}));
    require(noveltea::core::json_access::value_or(invalid_policies, "ok", false) && invalid_policies.at("diagnostics").size() == 2 &&
                invalid_policies.at("diagnostics").at(0).at("code") ==
                    "authoring.asset-memory-policy.label.duplicate",
            "Native scoped preparation preserves Unicode label and memory-ceiling diagnostics: " +
                noveltea::core::json_access::dump(invalid_policies));
    write(fixture.root / "project.yaml", profile_source);
    const auto pending = fixture.root / ".noveltea/transactions/pending";
    std::filesystem::create_directories(pending);
    write(pending / "sentinel", "do not recover");
    const auto blocked =
        command(jsoncons::json::object({{"action", "workspace-preflight"}, {"projectRoot", fixture.root.string()}}));
    require(!noveltea::core::json_access::value_or(blocked, "ok", true) && noveltea::core::json_access::value_or(blocked, "exitCode", 0) == 5 &&
                read(pending / "sentinel") == "do not recover",
            "Native preflight rejects pending transactions without recovering them.");
    const auto blocked_dry_run = command(jsoncons::json::object({{"action", "entity-create"},
                                          {"projectRoot", fixture.root.string()},
                                          {"collection", "rooms"},
                                          {"id", "pending-dry-run"},
                                          {"dryRun", true}}));
    require(!noveltea::core::json_access::value_or(blocked_dry_run, "ok", true) && noveltea::core::json_access::value_or(blocked_dry_run, "exitCode", 0) == 5 &&
                read(pending / "sentinel") == "do not recover" &&
                !std::filesystem::exists(fixture.root / "records/rooms/pending-dry-run.yaml"),
            "Native dry runs reject pending transactions without writes or recovery.");
    std::filesystem::remove_all(pending);
    write(room, room_bytes);

#if !defined(_WIN32)
    const auto assets = fixture.root / "assets";
    std::filesystem::create_directories(assets / "nested");
    write(assets / "nested/untracked.txt", "untracked");
    std::filesystem::create_directory_symlink(assets / "nested", assets / "alias");
    const auto alias_audit =
        command(jsoncons::json::object({{"action", "asset-audit"}, {"projectRoot", fixture.root.string()}}));
    require(noveltea::core::json_access::value_or(alias_audit, "ok", false) &&
                alias_audit.at("fields").at("untrackedFiles").size() == 2,
            "Asset audit inventories contained symlink directories under each logical path.");
    std::filesystem::create_directory_symlink(assets, assets / "nested/cycle");
    const auto cycle_audit =
        command(jsoncons::json::object({{"action", "asset-audit"}, {"projectRoot", fixture.root.string()}}));
    require(!noveltea::core::json_access::value_or(cycle_audit, "ok", true) &&
                cycle_audit.at("diagnostics").at(0).at("code") == "asset.audit.path_cycle",
            "Asset audit rejects directory cycles instead of ignoring their contents.");
    std::filesystem::remove(assets / "nested/cycle");
    std::filesystem::remove(assets / "alias");
    const auto outside =
        fixture.root.parent_path() / (fixture.root.filename().string() + "-outside");
    std::filesystem::create_directories(outside);
    write(outside / "source.txt", "outside");
    std::filesystem::create_directory_symlink(outside, fixture.root / "declared");
    std::filesystem::create_directories(fixture.root / "records/assets");
    write(fixture.root / "records/assets/escape.yaml",
          "id: escape\nlabel: Escape\ndata:\n  kind: data\n  source:\n    type: project-file\n    "
          "path: declared/source.txt\n  aliases: []\n  mimeType: text/plain\n  extension: .txt\n  "
          "imageMetadata: null\n");
    const auto escaped =
        command(jsoncons::json::object({{"action", "asset-audit"}, {"projectRoot", fixture.root.string()}}));
    require(
        !noveltea::core::json_access::value_or(escaped, "ok", true) &&
            escaped.at("diagnostics").at(0).at("code") == "asset.audit.path_escape",
        "Asset audit checks declared source containment outside the conventional assets tree: " +
            noveltea::core::json_access::dump(escaped));
    std::filesystem::remove(fixture.root / "records/assets/escape.yaml");
    std::filesystem::remove(fixture.root / "declared");
    std::filesystem::remove(fixture.root / "AGENTS.md");
    std::filesystem::create_symlink(outside / "source.txt", fixture.root / "AGENTS.md");
    const auto unsafe_agent =
        command(jsoncons::json::object({{"action", "workspace-preflight"}, {"projectRoot", fixture.root.string()}}));
    require(!noveltea::core::json_access::value_or(unsafe_agent, "ok", true) &&
                unsafe_agent.at("diagnostics").at(0).at("code") == "WORKSPACE_PATH_INVALID" &&
                read(outside / "source.txt") == "outside",
            "Agent preflight rejects bootstrap paths that escape the Project.");
    std::filesystem::remove(fixture.root / "AGENTS.md");
    std::filesystem::remove_all(outside);
#endif

    write(fixture.root / "scripts/notes.md", "# Script source notes\n");
    write(fixture.root / "i18n/notes.txt", "Untracked localization note\n");
    const auto native_preparation =
        command(jsoncons::json::object({{"action", "shader-preparation"}, {"projectRoot", fixture.root.string()}}));
    require(noveltea::core::json_access::value_or(native_preparation, "ok", false),
            "Native owner captures export generation: " + noveltea::core::json_access::dump(native_preparation) +
                noveltea::core::json_access::dump(disk_validate(jsoncons::json::object({{"projectRoot", fixture.root.string()}}))));
    require(
        native_preparation.at("sourceRevisions").at("project.yaml") ==
                noveltea::authoring::exact_source_revision(read(fixture.root / "project.yaml")) &&
            native_preparation.at("sourceRevisions")
                .at("project.yaml")
                .as<std::string>()
                .starts_with("xxh3-128:"),
        "Public native Project preparation emits XXH3-128 revisions with exact source bytes.");
    const Json pinned_export = Json::object({{"action", "project-export"},
                             {"projectRoot", fixture.root.string()},
                             {"pinnedProject", native_preparation.at("project")},
                             {"expectedSourceRevisions", native_preparation.at("sourceRevisions")},
                             {"outputPath", (fixture.root / "pinned.ntproject").string()}});
    const auto pinned_bundle = command(pinned_export);
    require(noveltea::core::json_access::value_or(pinned_bundle, "ok", false),
            "Native export consumes admitted pinned inputs: " + noveltea::core::json_access::dump(pinned_bundle));
    require(native_preparation.at("sourceRevisions").contains("scripts/notes.md") &&
                !native_preparation.at("sourceRevisions").contains("i18n/notes.txt") &&
                std::any_of((pinned_bundle.at("manifest").at("files")).array_range().begin(),
                            (pinned_bundle.at("manifest").at("files")).array_range().end(),
                            [](const Json& file) { return file.at("path") == "scripts/notes.md"; }),
            "Pinned portable export includes non-Lua scripts but excludes untracked i18n notes.");
    std::filesystem::remove(fixture.root / "pinned.ntproject");
    write(room, "invalid: [yaml\n");
    const auto stale_bundle = command(pinned_export);
    require(!noveltea::core::json_access::value_or(stale_bundle, "ok", true) && noveltea::core::json_access::value_or(stale_bundle, "kind", std::string("")) == "source-changed" &&
                !std::filesystem::exists(fixture.root / "pinned.ntproject"),
            "Pinned export rejects newer invalid bytes without readmitting their Project.");
    write(room, room_bytes);
    write(fixture.root / "records/rooms/new-generation.yaml", room_bytes);
    const auto changed_inventory = command(pinned_export);
    require(!noveltea::core::json_access::value_or(changed_inventory, "ok", true) &&
                noveltea::core::json_access::value_or(changed_inventory, "kind", std::string("")) == "source-changed",
            "Pinned export rejects new source membership without admitting a newer generation.");
    std::filesystem::remove(fixture.root / "records/rooms/new-generation.yaml");

    const auto manifest = fixture.root / "project.yaml";
    auto text = read(manifest);
    const auto offset = text.find("name: \"Native Cache\"");
    require(offset != std::string::npos, "Native owner manifest contains the original name.");
    text.replace(offset, std::string("name: \"Native Cache\"").size(), "name: \"External Name\"");
    {
        std::ofstream output(manifest, std::ios::binary | std::ios::trunc);
        output << text;
    }
    const auto prepared =
        command(jsoncons::json::object({{"action", "export-preparation"}, {"projectRoot", fixture.root.string()}}));
    require(noveltea::core::json_access::value_or(prepared, "ok", false) &&
                prepared.at("project").at("project").at("name") == "External Name",
            "A retained native Project observes external disk revisions before export.");
}

struct Fixture {
    std::filesystem::path root;
    explicit Fixture(const std::filesystem::path& source)
        : root(std::filesystem::temp_directory_path() /
               ("noveltea-cli-native-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
        std::filesystem::copy(source, root, std::filesystem::copy_options::recursive);
    }
    ~Fixture()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
};

void certify_icon_references(const std::filesystem::path& source)
{
    Fixture fixture(source);
    const auto dialogue = fixture.root / "records/dialogues/story.yaml";
    auto text = read(dialogue);
    const std::string first = "text: \"First [icon=red] [pause 750ms lock] signal.\"";
    require(text.find(first) != std::string::npos, "Fixture must contain its opening icon.");
    text.replace(text.find(first), first.size(), "localized: icon.probe");
    write(dialogue, text);
    const auto catalog = fixture.root / "i18n/messages.yaml";
    write(catalog, R"YAML(messages:
  11111111-1111-4111-8111-111111111231:
    key: icon.probe
    kind: named
    source: "[icon=red] [[icon=red]]"
  11111111-1111-4111-8111-111111111232:
    key: icon.literal
    kind: named
    source: "Literal [icon=red]"
structuredMessageIds: {}
)YAML");
    const auto locale_policy = fixture.root / "i18n/project.yaml";
    write(locale_policy,
          read(locale_policy) +
              "  fr:\n    supported: true\n    parentLocale: null\n    fontStack: null\n");
    std::filesystem::create_directories(fixture.root / "i18n/locales");
    const auto translation = fixture.root / "i18n/locales/fr.yaml";
    write(translation, "11111111-1111-4111-8111-111111111231:\n  origin: ai\n  review: "
                       "needs-review\n  sourceFingerprint: " +
                           noveltea::authoring::native_localization_tracking_fingerprint(
                               "[icon=red] [[icon=red]]") +
                           "\n  text: \"Bonjour [icon=red]\"\n");
    Json request = Json::object({{"action", "entity-usages"},
                 {"projectRoot", fixture.root.string()},
                 {"collection", "assets"},
                 {"id", "red"}});
    const auto usages = command(request);
    require(noveltea::core::json_access::value_or(usages, "ok", false), "Icon usages failed: " + noveltea::core::json_access::dump(usages));
    bool narrative = false, localized = false, translated = false;
    for (const auto& usage : (usages.at("usages")).array_range()) {
        if (usage.at("role") != "active-text-icon")
            continue;
        const auto path = usage.at("sourcePath").as<std::string>();
        narrative |= path.starts_with("/dialogues/story/");
        localized |= path == "/localization/messages/11111111-1111-4111-8111-111111111231/source";
        translated |=
            path == "/localization/translations/fr/11111111-1111-4111-8111-111111111231/text";
        require(path.find("111111111232") == std::string::npos,
                "An unbound literal Message must not be an icon usage.");
    }
    require(narrative && localized && translated,
            "Native usages omitted a narrative or localized icon.");
    std::string error;
    auto session = noveltea::authoring::ProjectSession::open(fixture.root, error);
    require(session != nullptr, "Cannot open icon graph fixture: " + error);
    const auto graph = noveltea::core::json_access::parse(session->semantic_graph(session->working_revision())).value();
    bool graph_narrative = false, graph_localized = false, graph_translated = false;
    for (const auto& edge : (graph.at("edges")).array_range()) {
        if (edge.at("role") != "active-text-icon" || edge.at("targetPath") != "/assets/red")
            continue;
        const auto path = edge.at("sourcePath").as<std::string>();
        graph_narrative |= path.starts_with("/dialogues/story/");
        graph_localized |=
            path == "/localization/messages/11111111-1111-4111-8111-111111111231/source";
        graph_translated |=
            path == "/localization/translations/fr/11111111-1111-4111-8111-111111111231/text";
    }
    require(graph_narrative && graph_localized && graph_translated,
            "Semantic graph omitted an icon reference.");
    session.reset();
    request["action"] = "entity-delete";
    request["dryRun"] = true;
    request["sourceRevision"] =
        noveltea::authoring::exact_source_revision(read(fixture.root / "records/assets/red.yaml"));
    require(!noveltea::core::json_access::value_or(command(request), "ok", false), "Referenced icon deletion must be blocked.");
    request["action"] = "entity-rename";
    request["toId"] = "red-renamed";
    request["dryRun"] = false;
    const auto renamed = command(request);
    require(noveltea::core::json_access::value_or(renamed, "ok", false), "Icon rename failed: " + noveltea::core::json_access::dump(renamed));
    require(read(dialogue).find("[icon=red-renamed]") != std::string::npos &&
                read(catalog).find("[icon=red-renamed] [[icon=red]]") != std::string::npos &&
                read(translation).find("Bonjour [icon=red-renamed]") != std::string::npos &&
                read(catalog).find("Literal [icon=red]") != std::string::npos,
            "Rename must rewrite admitted icon operands and preserve literal text.");
}

void certify_public_text_stage(const std::filesystem::path& source)
{
    Fixture fixture(source);
    const Json request = Json::object({{"projectRoot", fixture.root.string()}});
    const auto first = disk_validate(request);
    require(noveltea::core::json_access::value_or(first, "ok", false) && noveltea::core::json_access::value_or(first, "valid", false),
            "Public Feature Lab native validation must admit a clean initial generation");
    const auto baseline_diagnostics = first.at("cliDiagnostics");
    const auto check = [&](std::string_view path, std::string_view change) {
        const auto file = fixture.root / path;
        const auto original = read(file);
        write(file, original + std::string(change));
        const auto edited = disk_validate(request);
        const auto& work = edited.at("work");
        require(noveltea::core::json_access::value_or(edited, "ok", false) && noveltea::core::json_access::value_or(edited, "valid", false) &&
                    work.at("recheckedRecords") == 0 && work.at("globalStageExecutions") == 0 &&
                    work.at("globalStageReuses") == 1 && work.at("localizationRebuilds") == 0 &&
                    edited.at("cliDiagnostics") == baseline_diagnostics,
                "Public Feature Lab text content edit reuses unrelated stages: " +
                    std::string(path));
        write(file, original);
        const auto repaired = disk_validate(request);
        require(noveltea::core::json_access::value_or(repaired, "valid", false) &&
                    repaired.at("cliDiagnostics") == baseline_diagnostics &&
                    repaired.at("work").at("globalStageReuses") == 1,
                "Public Feature Lab text repair retains diagnostic parity: " + std::string(path));
    };
    check("scripts/notice-board.lua", "\n-- public Lua text-stage edit\n");
    check("records/layouts/notice-board/layout.rml", "\n<!-- public RML edit -->\n");
    check("records/layouts/notice-board/layout.rcss", "\n/* public RCSS edit */\n");
}

void certify_invalid_manifest_boundary(const std::filesystem::path& fixture_source)
{
    Fixture fixture(fixture_source);
    const auto path = fixture.root / "project.yaml";
    const auto original = read(path);
    for (const auto& [replacement, expected] :
         {std::pair<std::string, std::string>{"name: []", "schema.type"},
          {"name: [", "source.project"}}) {
        auto invalid = original;
        const auto offset = invalid.find("name: Feature Lab");
        require(offset != std::string::npos, "Manifest source fixture has expected Project name.");
        invalid.replace(offset, std::string("name: Feature Lab").size(), replacement);
        {
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            output << invalid;
        }
        const auto result = disk_validate(jsoncons::json::object({{"projectRoot", fixture.root.string()}}));
        require(noveltea::core::json_access::value_or(result, "ok", false) && !noveltea::core::json_access::value_or(result, "valid", true) &&
                    result.contains("diagnostics") && result.at("diagnostics").is_array() &&
                    std::any_of((result.at("diagnostics")).array_range().begin(), (result.at("diagnostics")).array_range().end(),
                                [&](const auto& diagnostic) {
                                    return noveltea::core::json_access::value_or(diagnostic, "code", std::string("")) == expected &&
                                           noveltea::core::json_access::value_or(diagnostic, "sourcePath", std::string("")) == "project.yaml";
                                }),
                "Native CLI cold manifest diagnostics are structured for " + replacement + ": " +
                    noveltea::core::json_access::dump(result));
    }
}

void certify_owner_default_stripping(const std::filesystem::path& fixture_source)
{
    Fixture fixture(fixture_source);
    const auto root = fixture.root.string();
    // Supply explicit defaults locally: the canonical Feature Lab no longer
    // carries these redundant members.
    write(fixture.root / "editor.yaml",
          "chapters:\n  records: {}\n  assignments: {}\ntags:\n  records: {}\n"
          "recordMetadata: {}\n");
    const auto policy_path = fixture.root / "i18n/project.yaml";
    auto policy = read(policy_path);
    if (policy.find("sourceLocaleLock:") == std::string::npos)
        policy += "sourceLocaleLock: null\n";
    write(policy_path, policy);
    for (const auto& [path, minimum] :
         {std::pair<std::string, int>{"editor.yaml", 3}, {"i18n/project.yaml", 1}}) {
        const auto before = read(fixture.root / path);
        const auto check = command(jsoncons::json::object({{"action", "fmt"},
                                    {"projectRoot", root},
                                    {"path", path},
                                    {"check", true},
                                    {"stripDefaults", true}}));
        require(noveltea::core::json_access::value_or(check, "ok", false) && check.at("removedDefaults").as<int>() >= minimum &&
                    read(fixture.root / path) == before,
                "Native fmt recognizes source-declared owner defaults without writing: " + path +
                    " " + noveltea::core::json_access::dump(check));
    }
    const auto layout_path = "records/layouts/feature-lab-hud/layout.yaml";
    auto source = read(fixture.root / layout_path);
    const auto start = source.find("data:\n");
    require(start != std::string::npos && source.find("  target: default-ui") == std::string::npos,
            "Layout metadata fixture supports default insertion.");
    source.insert(start + std::string("data:\n").size(), "  target: default-ui\n");
    {
        std::ofstream output(fixture.root / layout_path, std::ios::binary | std::ios::trunc);
        output << source;
    }
    const auto check = command(jsoncons::json::object({{"action", "fmt"},
                                {"projectRoot", root},
                                {"path", layout_path},
                                {"check", true},
                                {"stripDefaults", true}}));
    require(noveltea::core::json_access::value_or(check, "ok", false) && check.at("removedDefaults").as<int>() >= 1 &&
                read(fixture.root / layout_path) == source,
            "Native fmt supports nested Layout metadata omission without changing disk bytes: " +
                noveltea::core::json_access::dump(check));
    const auto empty_project =
        fixture.root.parent_path() / (fixture.root.filename().string() + "-fmt-manifest");
    std::error_code ignored;
    std::filesystem::remove_all(empty_project, ignored);
    const auto created = command(jsoncons::json::object({{"action", "project-create"},
                                  {"projectRoot", empty_project.string()},
                                  {"name", "Manifest Omission Fixture"}}));
    require(noveltea::core::json_access::value_or(created, "ok", false), "Native Manifest omission fixture must be creatable.");
    {
        std::ofstream manifest(empty_project / "project.yaml", std::ios::binary | std::ios::app);
        manifest << "entrypoint: null\nundefinedInteractionProgram: null\n";
    }
    const auto empty_manifest = read(empty_project / "project.yaml");
    const auto manifest_check = command(jsoncons::json::object({{"action", "fmt"},
                                         {"projectRoot", empty_project.string()},
                                         {"path", "project.yaml"},
                                         {"check", true},
                                         {"stripDefaults", true}}));
    require(noveltea::core::json_access::value_or(manifest_check, "ok", false) &&
                manifest_check.at("removedDefaults").as<int>() >= 1 &&
                read(empty_project / "project.yaml") == empty_manifest,
            "Native fmt compacts defaults in a valid Project Manifest without modifying it: " +
                noveltea::core::json_access::dump(manifest_check));
    std::filesystem::remove_all(empty_project, ignored);
}

void certify_asset_import(const std::filesystem::path& fixture_source)
{
    Fixture fixture(fixture_source);
    const auto root = fixture.root.string();
    {
        const auto staged = fixture.root / "comfyui-staged.webp";
        std::filesystem::copy_file(fixture.root / "assets/images/bedroom.webp", staged);
        const auto inspected = command(jsoncons::json::object({{"action", "asset-import"},
                                        {"projectRoot", root},
                                        {"paths", Json::array({staged.string()})},
                                        {"dryRun", true}}));
        require(noveltea::core::json_access::value_or(inspected, "ok", false),
                "Generated ComfyUI fixture must be valid image bytes.");
        const auto& image = inspected.at("fields").at("assets").at(0);
        require(
            image.at("contentHash") == independent_sha256(read(staged)),
            "Native generated image inspection must publish the independently verified SHA-256.");
        const auto output = Json(Json::object({{"format", "webp"},
                                 {"mimeType", "image/webp"},
                                 {"byteSize", std::filesystem::file_size(staged)},
                                 {"contentHash", image.at("contentHash")},
                                 {"width", image.at("width")},
                                 {"height", image.at("height")},
                                 {"hasAlpha", image.at("hasAlpha")}}));
        const Json request = Json::object({
            {"action", "comfyui-assets"},
            {"projectRoot", root},
            {"workflow", jsoncons::json::object({{"id", "certification-workflow"}, {"label", "Certification Workflow"}})},
            {"promptId", "fake-prompt"},
            {"dryRun", false},
            {"generated",
             Json::array(
                 {jsoncons::json::object({{"outputId", "images"}, {"stagedPath", staged.string()}, {"output", output}})})}});
        auto rejected = request;
        rejected["generated"][0]["output"]["contentHash"] = "sha256:untrusted";
        const auto invalid = command(rejected);
        require(!noveltea::core::json_access::value_or(invalid, "ok", false),
                "Generated ComfyUI source hash mismatch must fail before native publication.");
        rejected = request;
        rejected["expectedSourceGeneration"] = "sha256:stale";
        const auto stale = command(rejected);
        require(!noveltea::core::json_access::value_or(stale, "ok", false),
                "Generated ComfyUI source-generation change must prevent all Asset writes.");
        const auto committed = command(request);
        require(noveltea::core::json_access::value_or(committed, "ok", false) && committed.at("fields").at("assets").size() == 1,
                "Native ComfyUI Asset publication must commit its image: " + noveltea::core::json_access::dump(committed));
        const auto& published = committed.at("fields").at("assets").at(0);
        const auto id = published.at("assetId").as<std::string>();
        const auto asset_path =
            fixture.root / published.at("projectRelativePath").as<std::string>();
        const auto record = fixture.root / "records/assets" / (id + ".yaml");
        const auto metadata = command(jsoncons::json::object({{"action", "entity-inspect"},
                                       {"projectRoot", root},
                                       {"collection", "assets"},
                                       {"id", id}}));
        require(std::filesystem::is_regular_file(asset_path) && read(asset_path) == read(staged) &&
                    read(record).find("comfyui:certification-workflow:fake-prompt") !=
                        std::string::npos &&
                    noveltea::core::json_access::value_or(metadata, "ok", false) &&
                    metadata.at("fields").at("record").at("data").at("contentHash") ==
                        output.at("contentHash") &&
                    metadata.at("fields").at("record").at("data").at("preview").at(
                        "thumbnailRevision") == output.at("contentHash"),
                "Native ComfyUI Asset must persist exact source bytes and a schema-valid record.");
        const auto repeated = command(request);
        require(noveltea::core::json_access::value_or(repeated, "ok", false) &&
                    repeated.at("fields").at("assets").at(0).at("assetId") != id,
                "Independent ComfyUI runs must allocate collision-safe Asset identities.");
        const auto staged_sidecar = fixture.root / "comfyui-sidecar.noveltea-stage";
        const auto published_sidecar = fixture.root / "comfyui-sidecar.txt";
        const std::string sidecar_bytes = "Verified generated sidecar bytes.\n";
        write(staged_sidecar, sidecar_bytes);
        auto mixed = request;
        mixed["filesystemOutputs"] =
            Json::array({jsoncons::json::object({{"stagedPath", staged_sidecar.string()},
                          {"finalPath", published_sidecar.string()},
                          {"contentHash", independent_sha256(sidecar_bytes)},
                          {"force", false}})});
        auto rejected_mixed = mixed;
        rejected_mixed["filesystemOutputs"][0]["contentHash"] =
            "xxh3-128:00000000000000000000000000000000";
        const auto mismatched = command(rejected_mixed);
        require(!noveltea::core::json_access::value_or(mismatched, "ok", false) &&
                    std::filesystem::is_regular_file(staged_sidecar) &&
                    !std::filesystem::exists(published_sidecar),
                "Mixed ComfyUI publication rejects non-SHA-256 integrity hashes without writes.");
        const auto mixed_published = command(mixed);
        require(noveltea::core::json_access::value_or(mixed_published, "ok", false) &&
                    std::filesystem::is_regular_file(published_sidecar) &&
                    read(published_sidecar) == sidecar_bytes,
                "Native mixed ComfyUI filesystem publication accepts SHA-256-pinned sidecars: " +
                    noveltea::core::json_access::dump(mixed_published).substr(0, 600));
        std::filesystem::remove(staged);
    }
    for (const auto& [original, name, classification] :
         {std::tuple<std::string, std::string, std::string>{"assets/images/bedroom.webp",
                                                            "native-import-image.webp", "image"},
          {"assets/fonts/DejaVuSans.ttf", "native-import-font.ttf", "font"},
          {"assets/audio/notification.mp3", "native-import-audio.mp3", "audio"},
          {"assets/video/opaque-colors.mp4", "native-import-video.mp4", "video"}}) {
        const auto input = fixture.root / name;
        std::filesystem::copy_file(fixture.root / original, input);
        const auto checked = command(jsoncons::json::object({{"action", "asset-import"},
                                      {"projectRoot", root},
                                      {"paths", Json::array({input.string()})},
                                      {"dryRun", true}}));
        require(noveltea::core::json_access::value_or(checked, "ok", false) &&
                    checked.at("fields").at("assets").at(0).at("kind") == classification &&
                    !std::filesystem::exists(fixture.root / ("records/assets/native-import-" +
                                                             classification + ".yaml")),
                "Native import validates real Image/Font/Audio/Video bytes without writes: " +
                    name + " " + noveltea::core::json_access::dump(checked).substr(0, 500));
        std::filesystem::remove(input);
    }
    const auto source = fixture.root / "native-asset-import-note.txt";
    const std::string expected_content_hash =
        "sha256:9a6e1ebfa1cf0325d23dcdff56f58a1b95322a31de42ec25cf81a2da3b119ceb";
    {
        std::ofstream output(source, std::ios::binary);
        output << "Asset import has to commit the exact bytes.\n";
    }
    const auto destination = fixture.root / "assets/text/native-asset-import-note.txt";
    const auto record = fixture.root / "records/assets/native-asset-import-note.yaml";
    const auto dry = command(jsoncons::json::object({{"action", "asset-import"},
                              {"projectRoot", root},
                              {"paths", Json::array({source.string()})},
                              {"dryRun", true}}));
    require(noveltea::core::json_access::value_or(dry, "ok", false) && dry.at("fields").at("dryRun") == true &&
                dry.at("fields").at("assets").size() == 1 &&
                !std::filesystem::exists(destination) && !std::filesystem::exists(record),
            "Native dry-run Asset import has no physical side effects: " + noveltea::core::json_access::dump(dry));
    const auto rejected =
        command(jsoncons::json::object({{"action", "asset-import"},
                 {"projectRoot", root},
                 {"paths", Json::array({source.string(), (fixture.root / "missing.txt").string()})},
                 {"dryRun", false}}));
    require(!noveltea::core::json_access::value_or(rejected, "ok", false) && !std::filesystem::exists(destination) &&
                !std::filesystem::exists(record),
            "Native Asset import validates all inputs before creating targets.");
    const auto committed = command(jsoncons::json::object({{"action", "asset-import"},
                                    {"projectRoot", root},
                                    {"paths", Json::array({source.string()})},
                                    {"dryRun", false}}));
    require(
        noveltea::core::json_access::value_or(committed, "ok", false) && committed.at("fields").at("dryRun") == false &&
            std::filesystem::is_regular_file(destination) &&
            std::filesystem::is_regular_file(record) && read(destination) == read(source) &&
            committed.at("fields").at("assets").at(0).at("contentHash") == expected_content_hash &&
            read(record).find("contentHash: " + noveltea::core::json_access::dump(Json(expected_content_hash))) !=
                std::string::npos,
        "Native Asset import publishes one source and its record together: " + noveltea::core::json_access::dump(committed));
    require(noveltea::core::json_access::value_or(command(jsoncons::json::object({{"action", "entity-inspect"},
                     {"projectRoot", root},
                     {"collection", "assets"},
                     {"id", "native-asset-import-note"}}))
                , "ok", false),
            "Native imported Asset is admitted by the Project semantic validator.");
    const auto resolved = command(jsoncons::json::object({{"action", "asset-import"},
                                   {"projectRoot", root},
                                   {"paths", Json::array({destination.string()})},
                                   {"dryRun", false}}));
    require(noveltea::core::json_access::value_or(resolved, "ok", false) &&
                resolved.at("fields").at("assets").at(0).at("alreadyImported") == true,
            "Re-importing an existing physical Asset reports its existing record.");

    // Recreate a process crash between byte publication and YAML publication.
    // The next mutating native command must not mistake stale staging for a
    // YAML journal and must delete only bytes proven to belong to the old
    // uncommitted import.
    const auto lock = fixture.root / ".noveltea/asset-import.lock";
    const auto stage = fixture.root / ".noveltea/asset-import-staging/abandoned";
    const auto orphan = fixture.root / "assets/text/abandoned-import.txt";
    const auto create_interruption = [&](std::string actual) {
        std::filesystem::create_directories(lock);
        std::filesystem::create_directories(stage);
        {
            std::ofstream output(lock / "owner.json", std::ios::binary);
            output << noveltea::core::json_access::dump(Json(Json::object({{"pid", 2'000'000'000}}))) << '\n';
        }
        {
            std::ofstream output(stage / "0", std::ios::binary);
            output << actual;
        }
        std::filesystem::create_hard_link(stage / "0", orphan);
        {
            std::ofstream output(stage / "manifest.json", std::ios::binary);
            output << noveltea::core::json_access::dump(Json(Json::object({{"schema", "noveltea.native-asset-import"},
                           {"items",
                            Json::array({jsoncons::json::object({{"recordPath", "records/assets/abandoned-import.yaml"},
                                          {"recordRevision",
                                           noveltea::authoring::exact_source_revision("unused")},
                                          {"assetPath", "assets/text/abandoned-import.txt"},
                                          {"assetRevision",
                                           noveltea::authoring::exact_source_revision("unchanged")},
                                          {"external", true}})})}}))
                          )
                   << '\n';
        }
    };
    create_interruption("unchanged");
    const auto recovered = command(jsoncons::json::object({{"action", "asset-import"},
                                    {"projectRoot", root},
                                    {"paths", Json::array({destination.string()})},
                                    {"dryRun", false}}));
    require(noveltea::core::json_access::value_or(recovered, "ok", false) && !std::filesystem::exists(lock) &&
                !std::filesystem::exists(stage) && !std::filesystem::exists(orphan) &&
                read(destination) == read(source),
            "Dead import recovery deletes only exact unpublished binaries and preserves prior "
            "Assets: " +
                noveltea::core::json_access::dump(recovered));
    create_interruption("user-modified-content");
    const auto ambiguous = command(jsoncons::json::object({{"action", "asset-import"},
                                    {"projectRoot", root},
                                    {"paths", Json::array({destination.string()})},
                                    {"dryRun", false}}));
    require(
        !noveltea::core::json_access::value_or(ambiguous, "ok", false) && std::filesystem::exists(stage) &&
            read(orphan) == "user-modified-content" && read(destination) == read(source),
        "Recovery refuses to destroy binaries that no longer match the committed source proof.");
    std::filesystem::remove_all(lock);
    std::filesystem::remove_all(stage);
    std::filesystem::remove(orphan);
    create_interruption("unchanged");
    const auto later = fixture.root / "assets/text/abandoned-import-later.txt";
    {
        std::ofstream output(stage / "1", std::ios::binary);
        output << "user-modified-content";
    }
    std::filesystem::create_hard_link(stage / "1", later);
    auto journal = noveltea::core::json_access::parse(read(stage / "manifest.json")).value();
    journal.at("items").push_back(
        jsoncons::json::object({{"recordPath", "records/assets/abandoned-import-later.yaml"},
         {"recordRevision", noveltea::authoring::exact_source_revision("unused-later")},
         {"assetPath", "assets/text/abandoned-import-later.txt"},
         {"assetRevision", noveltea::authoring::exact_source_revision("expected-unmodified")},
         {"external", true}}));
    {
        std::ofstream output(stage / "manifest.json", std::ios::binary | std::ios::trunc);
        output << noveltea::core::json_access::dump(journal) << '\n';
    }
    const auto late_conflict = command(jsoncons::json::object({{"action", "asset-import"},
                                        {"projectRoot", root},
                                        {"paths", Json::array({destination.string()})},
                                        {"dryRun", false}}));
    require(!noveltea::core::json_access::value_or(late_conflict, "ok", false) && std::filesystem::exists(orphan) &&
                read(orphan) == "unchanged" && read(later) == "user-modified-content",
            "A later recovery conflict must not partially delete an earlier verified Asset.");
    std::filesystem::remove_all(lock);
    std::filesystem::remove_all(stage);
    std::filesystem::remove(orphan);
    std::filesystem::remove(later);
}

void certify(const std::filesystem::path& source)
{
    Fixture fixture(source);
    const auto root = fixture.root.string();
    {
        const auto new_project =
            fixture.root.parent_path() / (fixture.root.filename().string() + "-created");
        std::error_code ignored;
        std::filesystem::remove_all(new_project, ignored);
        const auto created = command(jsoncons::json::object({{"action", "project-create"},
                                      {"projectRoot", new_project.string()},
                                      {"name", "Native Workspace"}}));
        require(noveltea::core::json_access::value_or(created, "ok", false) &&
                    noveltea::core::json_access::value_or(created, "projectId", std::string("")) == "native-workspace" &&
                    std::filesystem::is_regular_file(new_project / "project.yaml") &&
                    read(new_project / "project.yaml")
                            .find("applicationId: org.noveltea.native-workspace") !=
                        std::string::npos &&
                    read(new_project / "project.yaml")
                            .find("saveNamespace: org.noveltea.native-workspace") !=
                        std::string::npos &&
                    read(new_project / "AGENTS.md")
                            .find("<!-- noveltea:managed-agent-bootstrap:start -->") !=
                        std::string::npos &&
                    read(new_project / ".gitignore").find("/dist/") != std::string::npos,
                "Native Project create publishes the canonical blank Workspace atomically: " +
                    noveltea::core::json_access::dump(created));
        const auto opened = command(jsoncons::json::object({{"action", "entity-inspect"},
                                     {"projectRoot", new_project.string()},
                                     {"collection", "scripts"},
                                     {"id", "bootstrap"}}));
        require(noveltea::core::json_access::value_or(opened, "ok", false),
                "Native created Project admits its canonical bootstrap Script source.");
        require(!noveltea::core::json_access::value_or(command(jsoncons::json::object({{"action", "project-create"},
                          {"projectRoot", new_project.string()},
                          {"name", "Another Project"}}))
                     , "ok", false),
                "Native Project creation refuses existing destinations without overwriting.");
        std::filesystem::remove_all(new_project, ignored);
    }
#ifdef _WIN32
    // Both disk validation and the CLI adapter receive UTF-8 JSON roots.
    // Their independent path adapters must resolve the same native wide path
    // even when the Windows process ACP cannot represent the directory name.
    const auto unicode_root = fixture.root / std::filesystem::path(u8"日本語-项目");
    std::filesystem::copy(source, unicode_root, std::filesystem::copy_options::recursive);
    const auto unicode_path = unicode_root.u8string();
    const auto unicode_utf8 = std::string(unicode_path.begin(), unicode_path.end());
    const auto disk_result = disk_validate(jsoncons::json::object({{"projectRoot", unicode_utf8}}));
    require(noveltea::core::json_access::value_or(disk_result, "ok", false) && noveltea::core::json_access::value_or(disk_result, "valid", false),
            "Windows disk validation accepts a UTF-8 Project root.");
    const auto command_result = command(jsoncons::json::object({{"action", "entity-inspect"},
                                         {"projectRoot", unicode_utf8},
                                         {"collection", "rooms"},
                                         {"id", "room-lifecycle-roundtrip"}}));
    require(noveltea::core::json_access::value_or(command_result, "ok", false),
            "Windows native command and disk validation agree on UTF-8 paths.");
#endif
    const auto path = fixture.root / "project.yaml";
    const auto baseline = read(path);
    const auto baseline_revision = noveltea::authoring::exact_source_revision(baseline);
    const auto inspect = command(jsoncons::json::object({{"action", "entity-inspect"},
                                  {"projectRoot", root},
                                  {"collection", "rooms"},
                                  {"id", "room-lifecycle-roundtrip"},
                                  {"provenance", true}}));
    require(noveltea::core::json_access::value_or(inspect, "ok", false), "Native CLI record inspection failed.");
    const auto rml_usages = command(jsoncons::json::object({{"action", "entity-usages"},
                                     {"projectRoot", root},
                                     {"collection", "interactables"},
                                     {"id", "alpha-board"}}));
    require(noveltea::core::json_access::value_or(rml_usages, "ok", false) &&
                std::any_of((rml_usages.at("usages")).array_range().begin(), (rml_usages.at("usages")).array_range().end(),
                            [](const Json& edge) {
                                return noveltea::core::json_access::value_or(edge, "role", std::string{}) ==
                                           "lua-possible-reference" &&
                                       noveltea::core::json_access::value_or(edge, "sourcePath", std::string{}) ==
                                           "project:/records/layouts/trigger-panel/layout.rml" &&
                                       edge.at("location").at("line") == 7 &&
                                       edge.at("location").at("column") == 118;
                            }),
            "Native usages includes possible Lua references in Layout RML event handlers.");
    {
        const auto untracked = fixture.root / "assets/text/native-audit-untracked.txt";
        std::filesystem::create_directories(untracked.parent_path());
        {
            std::ofstream output(untracked, std::ios::binary);
            output << "Untracked audit fixture.";
        }
        const auto unmodified_audit = command(jsoncons::json::object({{"action", "asset-audit"}, {"projectRoot", root}}));
        require(noveltea::core::json_access::value_or(unmodified_audit, "ok", false) &&
                    std::any_of((unmodified_audit.at("fields").at("untrackedFiles")).array_range().begin(),
                                (unmodified_audit.at("fields").at("untrackedFiles")).array_range().end(),
                                [](const Json& entry) {
                                    return entry.at("projectRelativePath") ==
                                               "assets/text/native-audit-untracked.txt" &&
                                           entry.at("kind") == "text";
                                }),
                "Native scoped Asset audit reports untracked Assets and their type.");
        const auto room = fixture.root / "records/rooms/active-text-finish.yaml";
        const auto saved_room = read(room);
        {
            std::ofstream output(room, std::ios::binary | std::ios::trunc);
            output << "id: active-text-finish\ndata:\n  bounds:\n    y: 1\n";
        }
        const auto scoped_audit = command(jsoncons::json::object({{"action", "asset-audit"}, {"projectRoot", root}}));
        require(noveltea::core::json_access::value_or(scoped_audit, "ok", false) &&
                    scoped_audit.at("fields").at("untrackedFiles") ==
                        unmodified_audit.at("fields").at("untrackedFiles"),
                "Asset audit remains available when an unrelated Room is malformed.");
        const auto malformed_validation = disk_validate(jsoncons::json::object({{"projectRoot", root}}));
        require(noveltea::core::json_access::value_or(malformed_validation, "ok", false) &&
                    std::any_of(
                        (malformed_validation.at("cliDiagnostics")).array_range().begin(),
                        (malformed_validation.at("cliDiagnostics")).array_range().end(),
                        [](const Json& issue) {
                            return noveltea::core::json_access::value_or(issue, "code", std::string{}) == "WORKSPACE_SOURCE_READ" &&
                                   noveltea::core::json_access::value_or(issue, "path", std::string{}) ==
                                       "/records/rooms/active-text-finish.yaml" &&
                                   noveltea::core::json_access::value_or(issue, "message", std::string{})
                                           .find("Quote numeric or ambiguous YAML mapping keys.") !=
                                       std::string::npos &&
                                   noveltea::core::json_access::value_or(issue, "line", 0) == 4 && noveltea::core::json_access::value_or(issue, "column", 0) == 5;
                        }),
                "Native public validation reports invalid Room YAML as a physical workspace "
                "read failure, not a semantic record finding.");
        {
            std::ofstream output(room, std::ios::binary | std::ios::trunc);
            output << saved_room;
        }
        std::filesystem::remove(untracked);
    }
    const auto& fields = inspect.at("fields");
    require(fields.at("record").at("id") == "room-lifecycle-roundtrip" &&
                fields.at("provenance").at("id") == "explicit",
            "CLI inspect returns effective fields and sparse-source provenance.");
    const auto usages = command(jsoncons::json::object({{"action", "entity-usages"},
                                 {"projectRoot", root},
                                 {"collection", "rooms"},
                                 {"id", "room-lifecycle-roundtrip"}}));
    require(noveltea::core::json_access::value_or(usages, "ok", false) && usages.at("usages").size() == 5 &&
                std::all_of(
                    (usages.at("usages")).array_range().begin(), (usages.at("usages")).array_range().end(),
                    [](const Json& item) {
                        return item.at("role") == "room-exit-target" &&
                               item.at("sourcePath").as<std::string>().ends_with("/target/$ref");
                    }),
            "Native read-only usages enumerates five exact Room exit edges.");
    require(!noveltea::core::json_access::value_or(command(jsoncons::json::object({{"action", "entity-usages"},
                      {"projectRoot", root},
                      {"collection", "rooms"},
                      {"id", "absent-room"}}))
                 , "ok", false),
            "Native usages does not return a misleading empty graph for missing records.");
    const auto material_usages = command(jsoncons::json::object({{"action", "entity-usages"},
                                          {"projectRoot", root},
                                          {"collection", "materials"},
                                          {"id", "engine2d-draw-contract"}}));
    require(noveltea::core::json_access::value_or(material_usages, "ok", false) && material_usages.at("usages").size() == 18,
            "Native uses match structured Material dependencies and lexical Lua candidates.");
    const auto variable_usages = command(jsoncons::json::object({{"action", "entity-usages"},
                                          {"projectRoot", root},
                                          {"collection", "variables"},
                                          {"id", "world-composition-enabled"}}));
    require(
        noveltea::core::json_access::value_or(variable_usages, "ok", false) && variable_usages.at("usages").size() == 4 &&
            std::count_if(
                (variable_usages.at("usages")).array_range().begin(), (variable_usages.at("usages")).array_range().end(),
                [](const Json& usage) { return usage.at("role") == "condition-variable"; }) == 1 &&
            std::count_if((variable_usages.at("usages")).array_range().begin(), (variable_usages.at("usages")).array_range().end(),
                          [](const Json& usage) {
                              return usage.at("role") == "lua-possible-reference";
                          }) == 3,
        "Native usages matches the retained Layout Condition and resolve-hook lexical evidence.");
    const auto asset_usages = command(jsoncons::json::object({{"action", "entity-usages"},
                                       {"projectRoot", root},
                                       {"collection", "assets"},
                                       {"id", "pilot-room-backdrop"}}));
    require(noveltea::core::json_access::value_or(asset_usages, "ok", false) && asset_usages.at("usages").size() == 49 &&
                std::count_if(
                    (asset_usages.at("usages")).array_range().begin(), (asset_usages.at("usages")).array_range().end(),
                    [](const Json& usage) {
                        return usage.at("role") == "explicit-ref" &&
                               usage.at("sourcePath").as<std::string>().find("/inline/nodes/") !=
                                   std::string::npos &&
                               usage.at("sourcePath")
                                   .as<std::string>()
                                   .ends_with("/visual/image/$ref");
                    }) == 42,
            "Native usages preserves inline Stage visual Image dependencies without retired "
            "Hotspot edges.");
    const auto animation_usages = command(jsoncons::json::object({{"action", "entity-usages"},
                                           {"projectRoot", root},
                                           {"collection", "animations"},
                                           {"id", "custom-board-loop"}}));
    require(noveltea::core::json_access::value_or(animation_usages, "ok", false) && animation_usages.at("usages").size() == 7 &&
                std::count_if((animation_usages.at("usages")).array_range().begin(),
                              (animation_usages.at("usages")).array_range().end(),
                              [](const Json& usage) {
                                  return usage.at("role") == "hotspot-source-image";
                              }) == 6,
            "Native usages preserves Interactable visual and nested hotspot Animation edges.");
    const auto unknown = command(jsoncons::json::object({{"action", "entity-inspect"},
                                  {"projectRoot", root},
                                  {"collection", "rooms"},
                                  {"id", "missing"}}));
    require(unknown.at("ok") == false, "Unknown native records must be rejected.");
    require(!noveltea::core::json_access::value_or(command(jsoncons::json::object({{"action", "entity-delete"},
                      {"projectRoot", root},
                      {"collection", "../../outside"},
                      {"id", "project"},
                      {"dryRun", false},
                      {"sourceRevision", baseline_revision}}))
                    , "ok", false) &&
                read(path) == baseline,
            "Native entity mutations reject physical path injection via collection names.");

    const auto runtime_preparation =
        command(jsoncons::json::object({{"action", "runtime-package-preparation"}, {"projectRoot", root}}));
    require(noveltea::core::json_access::value_or(runtime_preparation, "ok", false) &&
                runtime_preparation.at("runtimeIntent") == "runtime-package-export" &&
                runtime_preparation.at("profile") ==
                    runtime_preparation.at("project").at("export").at("runtime") &&
                runtime_preparation.at("profile").at("kind") == "runtime" &&
                runtime_preparation.at("projectIdentity") ==
                    runtime_preparation.at("project").at("project") &&
                runtime_preparation.at("sourceGeneration").is_string() &&
                runtime_preparation.at("sourceOverlays").is_object() &&
                runtime_preparation.at("referencedAssetIds").is_array() &&
                runtime_preparation.at("cliDiagnostics").is_array() &&
                runtime_preparation.at("sourcePaths").size() ==
                    runtime_preparation.at("sourceRevisions").size(),
            "Native Runtime Package preparation uses the admitted complete Project, the "
            "selected runtime profile, and generation-pinned downstream inputs.");
    require(!noveltea::core::json_access::value_or(command(jsoncons::json::object({{"action", "runtime-package-preparation"},
                      {"projectRoot", root},
                      {"profileId", "unselected-profile"}}))
                 , "ok", false),
            "Native runtime preparation must reject unselected export profiles.");
    const auto platform_preparation =
        command(jsoncons::json::object({{"action", "platform-export-preparation"}, {"projectRoot", root}}));
    require(noveltea::core::json_access::value_or(platform_preparation, "ok", false) &&
                platform_preparation.at("runtimeIntent") == "platform-export" &&
                platform_preparation.at("projectIdentity") ==
                    runtime_preparation.at("projectIdentity") &&
                platform_preparation.at("sourceGeneration") ==
                    runtime_preparation.at("sourceGeneration") &&
                platform_preparation.at("sourceRevisions") ==
                    runtime_preparation.at("sourceRevisions") &&
                platform_preparation.at("referencedAssetIds") ==
                    runtime_preparation.at("referencedAssetIds"),
            "Platform export preparation shares the exact native Project generation and "
            "Runtime Package input authority.");

    const Json replacement =
        Json::array({jsoncons::json::object({{"op", "replace"}, {"path", "/project/name"}, {"value", "CLI Native"}})});
    const auto probing_bundle = fixture.root / "probed.ntproject";
    const auto probe_request = noveltea::core::json_access::dump(Json(Json::object({
        {"action", "project-export"},
        {"projectRoot", root},
        {"outputPath",
         probing_bundle.string()}})));
    const auto probe_length = noveltea_tooling_native_project_commands_json(
        reinterpret_cast<const std::uint8_t*>(probe_request.data()), probe_request.size(), nullptr,
        0);
    std::vector<std::uint8_t> probe_output(static_cast<std::size_t>(probe_length));
    const auto rejected_length = noveltea_tooling_native_project_commands_json(
        reinterpret_cast<const std::uint8_t*>(probe_request.data()), probe_request.size(),
        probe_output.data(), probe_output.size());
    require(rejected_length == probe_length &&
                !noveltea::core::json_access::value_or(noveltea::core::json_access::parse(std::string_view(reinterpret_cast<const char*>(probe_output.data()), probe_output.size())).value(), "ok", false) &&
                !std::filesystem::exists(probing_bundle),
            "A two-pass native C API size probe must not export a Project.");
    require(command(jsoncons::json::object({{"action", 99}, {"projectRoot", root}})).at("ok") == false,
            "Malformed native CLI action must reject without terminating the process.");
    require(command(jsoncons::json::object({{"action", "localization-targets"},
                     {"projectRoot", root},
                     {"locale", "ja"},
                     {"messageIds", Json::array()},
                     {"operation", "inspect"},
                     {"dryRun", 7}}))
                    .at("ok") == false,
            "Malformed native localization options fail without terminating the process.");
    const auto dry = command(jsoncons::json::object({{"action", "scoped-edit"},
                              {"projectRoot", root},
                              {"patches", replacement},
                              {"dryRun", true}}));
    require(noveltea::core::json_access::value_or(dry, "ok", false) && dry.at("affectedOwners") == Json::array({"project"}) &&
                read(path) == baseline,
            "CLI dry-run reports affected owners without writing.");
    const auto stale = command(jsoncons::json::object({{"action", "scoped-edit"},
                                {"projectRoot", root},
                                {"patches", replacement},
                                {"dryRun", false},
                                {"expectedWorkingRevision", 0},
                                {"diskPreconditions", jsoncons::json::object({{"project", "sha256:stale"}})}}));
    require(stale.at("ok") == false && read(path) == baseline,
            "Stale disk preconditions fail closed before any writes.");
    const auto invalid =
        command(jsoncons::json::object({{"action", "scoped-edit"},
                 {"projectRoot", root},
                 {"patches",
                  Json::array({jsoncons::json::object({{"op", "replace"}, {"path", "/project/name"}, {"value", "Invalid"}}),
                               jsoncons::json::object({{"op", "replace"},
                                {"path", "/rooms/room-lifecycle-roundtrip/id"},
                                {"value", "wrong-id"}})})},
                 {"dryRun", false}}));
    require(invalid.at("ok") == false && read(path) == baseline,
            "Cross-owner invalid edits cannot persist a partial Project transaction.");
    const auto no_preconditions = command(jsoncons::json::object({{"action", "scoped-edit"},
                                           {"projectRoot", root},
                                           {"patches", replacement},
                                           {"expectedWorkingRevision", 0},
                                           {"dryRun", false}}));
    require(no_preconditions.at("ok") == false && read(path) == baseline,
            "A CLI commit without exact per-owner disk preconditions must fail closed.");
    const auto committed = command(jsoncons::json::object({{"action", "scoped-edit"},
                                    {"projectRoot", root},
                                    {"patches", replacement},
                                    {"dryRun", false},
                                    {"expectedWorkingRevision", 0},
                                    {"diskPreconditions", jsoncons::json::object({{"project", baseline_revision}})}}));
    require(noveltea::core::json_access::value_or(committed, "ok", false) &&
                committed.at("savedOwners") == Json::array({"project"}) && read(path) != baseline &&
                read(path).find("CLI Native") != std::string::npos,
            "A native CLI scoped edit commits the selected source transaction.");
    const auto prepared = command(jsoncons::json::object({{"action", "export-preparation"}, {"projectRoot", root}}));
    require(noveltea::core::json_access::value_or(prepared, "ok", false) &&
                prepared.at("project").at("project").at("name") == "CLI Native" &&
                std::find((prepared.at("sourcePaths")).array_range().begin(), (prepared.at("sourcePaths")).array_range().end(),
                          "project.yaml") != (prepared.at("sourcePaths")).array_range().end(),
            "Export preparation returns verified effective Project and owned source inventory.");
    require(command(jsoncons::json::object({{"action", "bogus"}, {"projectRoot", root}})).at("ok") == false,
            "Unknown CLI operations are rejected.");

    const auto room_path = fixture.root / "records/rooms/room-lifecycle-roundtrip.yaml";
    auto room_source = read(room_path);
    const auto insert = room_source.find("data:\n");
    require(insert != std::string::npos, "Fixture has expected Room data source.");
    room_source.insert(insert + std::string("data:\n").size(), "  features: []\n");
    const auto exit_direction = room_source.find("      direction: west\n");
    require(exit_direction != std::string::npos, "Fixture has an exit with omitted defaults.");
    room_source.insert(exit_direction + std::string("      direction: west\n").size(),
                       "      onRejected: [] # keep my note\n");
    {
        std::ofstream out(room_path, std::ios::binary | std::ios::trunc);
        out << room_source;
    }
    const auto physical = std::string("records/rooms/room-lifecycle-roundtrip.yaml");
    const auto before_fmt = command(jsoncons::json::object({{"action", "entity-inspect"},
                                     {"projectRoot", root},
                                     {"collection", "rooms"},
                                     {"id", "room-lifecycle-roundtrip"}}));
    require(noveltea::core::json_access::value_or(before_fmt, "ok", false), "Defaulted fixture record is valid.");
    const auto whole_strip = command(jsoncons::json::object({{"action", "fmt"},
                                      {"projectRoot", root},
                                      {"path", "records/rooms/room-lifecycle-roundtrip.yaml"},
                                      {"check", true},
                                      {"stripDefaults", true}}));
    require(noveltea::core::json_access::value_or(whole_strip, "ok", false) && whole_strip.at("changed") == true &&
                whole_strip.at("removedDefaults").as<std::size_t>() > 0 &&
                read(room_path) == room_source,
            "Whole-source native fmt includes semantic default stripping in check mode: " +
                noveltea::core::json_access::dump(whole_strip).substr(0, 600));
    const auto check = command(jsoncons::json::object({{"action", "fmt-strip-defaults"},
                                {"projectRoot", root},
                                {"path", physical},
                                {"check", true}}));
    require(
        noveltea::core::json_access::value_or(check, "ok", false) && noveltea::core::json_access::value_or(check, "changed", false) && read(room_path) == room_source,
        "Native sparse format check detects removable defaults without writing: " + noveltea::core::json_access::dump(check));
    const auto before_revision = noveltea::authoring::exact_source_revision(room_source);
    const auto stale_fmt = command(jsoncons::json::object({{"action", "fmt-strip-defaults"},
                                    {"projectRoot", root},
                                    {"path", physical},
                                    {"check", false},
                                    {"sourceRevision", "sha256:stale"}}));
    require(stale_fmt.at("ok") == false && read(room_path) == room_source,
            "Native format refuses stale revision preconditions.");
    const auto formatted = command(jsoncons::json::object({{"action", "fmt-strip-defaults"},
                                    {"projectRoot", root},
                                    {"path", physical},
                                    {"check", false},
                                    {"sourceRevision", before_revision}}));
    require(noveltea::core::json_access::value_or(formatted, "ok", false) && formatted.at("writes") == Json::array({physical}) &&
                read(room_path).find("  features: []") == std::string::npos &&
                read(room_path).find("onRejected: [] # keep my note") != std::string::npos,
            "Sparse compaction atomically omits only unannotated default values.");
    const auto after_fmt = command(jsoncons::json::object({{"action", "entity-inspect"},
                                    {"projectRoot", root},
                                    {"collection", "rooms"},
                                    {"id", "room-lifecycle-roundtrip"}}));
    require(noveltea::core::json_access::value_or(after_fmt, "ok", false) &&
                after_fmt.at("fields").at("record") == before_fmt.at("fields").at("record"),
            "Native formatter retains exact effective Project record semantics: " +
                noveltea::core::json_access::dump(after_fmt).substr(0, 800));

    const auto variable_path = fixture.root / "records/variables/background-deliveries.yaml";
    const auto original_variable = read(variable_path);
    {
        std::ofstream output(variable_path, std::ios::app);
        output << "  nullable: false\n  scope: global\n";
    }
    const auto explicit_variable = read(variable_path);
    const auto variable_fmt = command(jsoncons::json::object({{"action", "fmt"},
                                       {"projectRoot", root},
                                       {"path", "records/variables/background-deliveries.yaml"},
                                       {"check", true},
                                       {"stripDefaults", true}}));
    require(noveltea::core::json_access::value_or(variable_fmt, "ok", false) && noveltea::core::json_access::value_or(variable_fmt, "changed", false) &&
                variable_fmt.at("removedDefaults").as<std::size_t>() == 2 &&
                read(variable_path) == explicit_variable,
            "Native fmt --strip-defaults detects explicit Variable nullable/scope defaults: " +
                noveltea::core::json_access::dump(variable_fmt));
    const auto variable_commit =
        command(jsoncons::json::object({{"action", "fmt"},
                 {"projectRoot", root},
                 {"path", "records/variables/background-deliveries.yaml"},
                 {"check", false},
                 {"stripDefaults", true},
                 {"diskPreconditions",
                  jsoncons::json::object({{"records/variables/background-deliveries.yaml",
                    noveltea::authoring::exact_source_revision(explicit_variable)}})}}));
    require(noveltea::core::json_access::value_or(variable_commit, "ok", false) &&
                read(variable_path).find("nullable:") == std::string::npos &&
                read(variable_path).find("scope:") == std::string::npos,
            "Variable compaction commits via the same revision-checked semantic writer: " +
                noveltea::core::json_access::dump(variable_commit));

    const auto typography_path = fixture.root / "typography.yaml";
    auto typography_source = read(typography_path);
    const std::string font_key = "    regular: dejavusans\n";
    const auto font = typography_source.find(font_key);
    require(font != std::string::npos, "Typography fixture has a DejaVu font family.");
    typography_source.insert(font + font_key.size(), "    syntheticStyles: true\n");
    {
        std::ofstream output(typography_path, std::ios::binary | std::ios::trunc);
        output << typography_source;
    }
    const auto typography_fmt = command(jsoncons::json::object({{"action", "fmt"},
                                         {"projectRoot", root},
                                         {"path", "typography.yaml"},
                                         {"check", true},
                                         {"stripDefaults", true}}));
    require(noveltea::core::json_access::value_or(typography_fmt, "ok", false) && noveltea::core::json_access::value_or(typography_fmt, "changed", false) &&
                typography_fmt.at("removedDefaults").as<std::size_t>() >= 1 &&
                read(typography_path) == typography_source,
            "Typography default check must be read-only: " + noveltea::core::json_access::dump(typography_fmt));
    const auto typography_commit =
        command(jsoncons::json::object({{"action", "fmt"},
                 {"projectRoot", root},
                 {"path", "typography.yaml"},
                 {"check", false},
                 {"stripDefaults", true},
                 {"diskPreconditions", typography_fmt.at("diskPreconditions")}}));
    require(noveltea::core::json_access::value_or(typography_commit, "ok", false) &&
                read(typography_path).find("syntheticStyles: true") == std::string::npos &&
                read(typography_path).find("regular: dejavusans") != std::string::npos,
            "Typography default compaction preserves the authored font reference: " +
                noveltea::core::json_access::dump(typography_commit));

    const auto locale_file = fixture.root / "i18n/locales/ja.yaml";
    const std::string message_id = "25700000-0000-4000-8000-000000000002";
    const auto inspect_target = command(jsoncons::json::object({{"action", "localization-targets"},
                                         {"projectRoot", root},
                                         {"operation", "inspect"},
                                         {"locale", "ja"},
                                         {"messageIds", Json::array({message_id})}}));
    require(noveltea::core::json_access::value_or(inspect_target, "ok", false) && inspect_target.at("fingerprints").at(message_id) ==
                                                     "fnv1a:65a40d0410f846f876a25a3adf231834",
            "Native named Message semantic fingerprints match TypeScript tracking identity: " +
                noveltea::core::json_access::dump(inspect_target));
    const Json managed_ids = Json::array(
        {"9a53c6c6-c7ce-5c62-907d-7d6c124e7456", "b97bfd6f-e54d-5a4b-9c0f-5b157f56b1bf"});
    const auto managed = command(jsoncons::json::object({{"action", "localization-targets"},
                                  {"projectRoot", root},
                                  {"operation", "inspect"},
                                  {"locale", "fr"},
                                  {"messageIds", managed_ids}}));
    require(noveltea::core::json_access::value_or(managed, "ok", false) &&
                managed.at("fingerprints").at("9a53c6c6-c7ce-5c62-907d-7d6c124e7456") ==
                    "fnv1a:37806bfd126ea9297f3c6657a962f44d" &&
                managed.at("fingerprints").at("b97bfd6f-e54d-5a4b-9c0f-5b157f56b1bf") ==
                    "fnv1a:0c1d0b3250f54a2e90d523bc96000de2",
            "Managed Lua and RML localization fingerprints match the installed CLI views: " +
                noveltea::core::json_access::dump(managed).substr(0, 500));
    const auto structured =
        command(jsoncons::json::object({{"action", "localization-targets"},
                 {"projectRoot", root},
                 {"operation", "inspect"},
                 {"locale", "fr"},
                 {"messageIds", Json::array({"07203395-f20c-5d69-8d8b-2547b934eaa5"})}}));
    require(noveltea::core::json_access::value_or(structured, "ok", false) &&
                structured.at("fingerprints").at("07203395-f20c-5d69-8d8b-2547b934eaa5") ==
                    "fnv1a:536441f154618d856ff8cf4743485301",
            "Native translation acceptance includes structured semantic Messages: " +
                noveltea::core::json_access::dump(structured).substr(0, 480));

    const auto locale_before = read(locale_file);
    const auto review =
        command(jsoncons::json::object({{"action", "localization-targets"},
                 {"projectRoot", root},
                 {"operation", "review"},
                 {"locale", "ja"},
                 {"messageIds", Json::array({message_id})},
                 {"dryRun", false},
                 {"expectedSourceGeneration", inspect_target.at("sourceGeneration")},
                 {"sourceRevision", noveltea::authoring::exact_source_revision(locale_before)}}));
    require(noveltea::core::json_access::value_or(review, "ok", false) && read(locale_file) != locale_before &&
                review.at("writes") == Json::array({"i18n/locales/ja.yaml"}),
            "Native translation review persists through scoped YAML transaction: " + noveltea::core::json_access::dump(review));
    const auto stale_accept = command(jsoncons::json::object({{"action", "localization-targets"},
                                       {"projectRoot", root},
                                       {"operation", "accept"},
                                       {"locale", "ja"},
                                       {"messageIds", Json::array({message_id})},
                                       {"dryRun", false},
                                       {"sourceRevision", "sha256:stale"}}));
    const auto after_review = read(locale_file);
    require(stale_accept.at("ok") == false && read(locale_file) == after_review,
            "Localization review/accept transaction rejects stale source revisions.");

    const std::string active_text_message = "25700000-0000-4000-8000-000000000099";
    {
        const auto named_path = fixture.root / "i18n/messages.yaml";
        auto named = read(named_path);
        const auto marker = named.find("structuredMessageIds:");
        require(marker != std::string::npos, "Named Message fixture has its final tracking root.");
        named.insert(marker, "  " + active_text_message +
                                 ":\n"
                                 "    key: lab.active-text-fingerprint\n"
                                 "    kind: named\n"
                                 "    source: 'Visit [obj=bridge]Bridge[/obj] and [[label|id]] "
                                 "[obj=door]![/obj]'\n");
        std::ofstream out(named_path, std::ios::binary | std::ios::trunc);
        out << named;
    }
    const auto active_text = command(jsoncons::json::object({{"action", "localization-targets"},
                                      {"projectRoot", root},
                                      {"operation", "inspect"},
                                      {"locale", "ja"},
                                      {"messageIds", Json::array({active_text_message})}}));
    require(noveltea::core::json_access::value_or(active_text, "ok", false) &&
                active_text.at("fingerprints").at(active_text_message) ==
                    "fnv1a:3b4cb53bab3973ef599db52999d5742b",
            "Native named-Message fingerprint retains ActiveText object identity, literal brackets "
            "and cue order: " +
                noveltea::core::json_access::dump(active_text).substr(0, 430));

    std::filesystem::create_directories(fixture.root / "workflows/.git");
    std::filesystem::create_directories(fixture.root / "workflows/.noveltea");
    {
        std::ofstream(fixture.root / "workflows/keep.lua") << "return true\n";
        std::ofstream(fixture.root / "workflows/.git/private.txt") << "not portable\n";
        std::ofstream(fixture.root / "workflows/.noveltea/private.txt") << "not portable\n";
    }
    const auto bundle = fixture.root / "bundle.ntproject";
    const auto exported = command(
        jsoncons::json::object({{"action", "project-export"}, {"projectRoot", root}, {"outputPath", bundle.string()}}));
    require(noveltea::core::json_access::value_or(exported, "ok", false) && std::filesystem::is_regular_file(bundle) &&
                exported.at("manifest").at("schema") == "noveltea.project.bundle",
            "Native editable Project export must produce the current portable contract: " +
                noveltea::core::json_access::dump(exported).substr(0, 600));
    const auto& files = exported.at("manifest").at("files");
    for (const auto& file : (files).array_range()) {
        const auto relative = file.at("path").as<std::string>();
        require(file.at("sha256") == independent_sha256(read(fixture.root / relative)),
                "Portable bundle manifest SHA-256 must equal the independent file digest: " +
                    relative);
    }
    require(
        std::any_of(files.array_range().begin(), files.array_range().end(),
                    [](const Json& entry) { return entry.at("path") == "workflows/keep.lua"; }) &&
            std::none_of(files.array_range().begin(), files.array_range().end(),
                         [](const Json& entry) {
                             return entry.at("path").as<std::string>().find("private.txt") !=
                                    std::string::npos;
                         }),
        "Portable Project export includes workflows but excludes nested VCS and local state.");
    const auto destination = fixture.root / ".imports" / "copy";
    const auto imported = command(jsoncons::json::object({{"action", "project-import"},
                                   {"bundlePath", bundle.string()},
                                   {"destination", destination.string()}}));
    require(noveltea::core::json_access::value_or(imported, "ok", false) &&
                read(destination / "project.yaml") == read(fixture.root / "project.yaml") &&
                read(destination / "i18n/locales/ja.yaml") == read(locale_file),
            "Native imported Project must preserve authored sources byte-for-byte: " +
                noveltea::core::json_access::dump(imported).substr(0, 600));
    const auto collision = command(jsoncons::json::object({{"action", "project-import"},
                                    {"bundlePath", bundle.string()},
                                    {"destination", destination.string()}}));
    require(collision.at("ok") == false, "Portable import must refuse existing destination.");
    const auto invalid_bundle = fixture.root / "corrupt.ntproject";
    auto zip = read(bundle);
    require(zip.size() > 128, "ZIP fixture must have a payload.");
    zip[100] ^= 1;
    {
        std::ofstream out(invalid_bundle, std::ios::binary | std::ios::trunc);
        out.write(zip.data(), static_cast<std::streamsize>(zip.size()));
    }
    const auto corrupt =
        command(jsoncons::json::object({{"action", "project-import"},
                 {"bundlePath", invalid_bundle.string()},
                 {"destination", (fixture.root / ".imports" / "rejected").string()}}));
    require(corrupt.at("ok") == false &&
                !std::filesystem::exists(fixture.root / ".imports" / "rejected"),
            "Corrupt archive cannot materialize a partial imported Project.");
    require(noveltea::core::json_access::value_or(corrupt, "kind", std::string{}) == "invalid-bundle",
            "Corrupt ZIP CRC must return a typed invalid-bundle rejection without throwing.");

    const auto clean_sync =
        command(jsoncons::json::object({{"action", "localization-sync"}, {"projectRoot", root}, {"dryRun", true}}));
    require(noveltea::core::json_access::value_or(clean_sync, "ok", false) && !clean_sync.at("changed").as<bool>() &&
                clean_sync.at("structuredMessageCount") == 1156 &&
                clean_sync.at("preservedMessageIds").size() == 9,
            "Unchanged Feature Lab localization sync must retain every tracked ID and all 1156 "
            "structured Messages: " +
                noveltea::core::json_access::dump(clean_sync).substr(0, 1200));

    const auto scene = fixture.root / "records/scenes/localized-story.yaml";
    const auto original_scene = read(scene);
    const std::string needle =
        "assert(noveltea.layouts.mount('language-board', 'language-board', {owner='session'}))";
    const auto location = original_scene.find(needle);
    require(location != std::string::npos, "Fixture contains the managed Lua source anchor.");
    auto changed_scene = original_scene;
    changed_scene.insert(location + needle.size(),
                         "; noveltea.notify(Text.tr('Native sync newly added marker'))");
    {
        std::ofstream stream(scene, std::ios::binary | std::ios::trunc);
        stream << changed_scene;
    }
    const auto tracking = fixture.root / "i18n/tracking.yaml";
    const auto original_tracking = read(tracking);
    const auto dry_sync =
        command(jsoncons::json::object({{"action", "localization-sync"}, {"projectRoot", root}, {"dryRun", true}}));
    require(noveltea::core::json_access::value_or(dry_sync, "ok", false) && dry_sync.at("changed") == true &&
                dry_sync.at("materializedMessageIds") ==
                    Json::array({"f1c2e35b-6b69-51b7-8186-39115dd0e7cb"}) &&
                dry_sync.at("preservedMessageIds").size() == 9 &&
                read(tracking) == original_tracking,
            "New inline Lua Message gets the exact TypeScript deterministic identity without "
            "writing during dry-run.");
    const auto stale_sync = command(jsoncons::json::object({{"action", "localization-sync"},
                                     {"projectRoot", root},
                                     {"dryRun", false},
                                     {"sourceRevision", "sha256:stale"}}));
    require(!noveltea::core::json_access::value_or(stale_sync, "ok", false) && read(tracking) == original_tracking,
            "Native sync write requires an exact tracking source revision.");
    const auto stale_generation_sync = command(
        jsoncons::json::object({{"action", "localization-sync"},
         {"projectRoot", root},
         {"dryRun", false},
         {"expectedSourceGeneration", clean_sync.at("sourceGeneration")},
         {"sourceRevision", noveltea::authoring::exact_source_revision(original_tracking)}}));
    require(!noveltea::core::json_access::value_or(stale_generation_sync, "ok", false) && read(tracking) == original_tracking,
            "Native sync rejects an unchanged YAML target when the managed Lua source generation "
            "has changed since planning.");
    const auto updated_sync = command(
        jsoncons::json::object({{"action", "localization-sync"},
         {"projectRoot", root},
         {"dryRun", false},
         {"expectedSourceGeneration", dry_sync.at("sourceGeneration")},
         {"sourceRevision", noveltea::authoring::exact_source_revision(original_tracking)}}));
    require(noveltea::core::json_access::value_or(updated_sync, "ok", false) &&
                updated_sync.at("writes") == Json::array({"i18n/tracking.yaml"}) &&
                read(tracking).find("f1c2e35b-6b69-51b7-8186-39115dd0e7cb") != std::string::npos &&
                read(scene) == changed_scene,
            "Native localization sync atomically saves the tracked source only and preserves "
            "the original managed Lua text: " +
                noveltea::core::json_access::dump(updated_sync).substr(0, 400));
    const auto repeated_sync =
        command(jsoncons::json::object({{"action", "localization-sync"}, {"projectRoot", root}, {"dryRun", true}}));
    require(noveltea::core::json_access::value_or(repeated_sync, "ok", false) && repeated_sync.at("changed") == false &&
                repeated_sync.at("preservedMessageIds").size() == 10,
            "Reopened tracked source is valid and repeated sync remains stable.");

    // New deterministic Message identities must be applied through native
    // transactional source editing, not just reported in a dry-run plan.
    auto removed_scene = read(scene);
    const auto call_at = removed_scene.find(needle);
    require(call_at != std::string::npos, "Fixture contains the Lua anchor.");
    removed_scene.insert(call_at + needle.size(),
                         "; noveltea.notify(Text.tr('Native reconcile newly added marker'))");
    {
        std::ofstream stream(scene, std::ios::binary | std::ios::trunc);
        stream << removed_scene;
    }
    const std::string workspace_revision = "sha256:certification-native-reconciliation";
    const auto plan_response = command(jsoncons::json::object({{"action", "localization-reconcile"},
                                        {"projectRoot", root},
                                        {"workspaceRevision", workspace_revision}}));
    require(noveltea::core::json_access::value_or(plan_response, "ok", false) &&
                plan_response.at("plan").at("deterministicChanged") == true &&
                plan_response.at("plan").at("groups").empty(),
            "Native reconciliation identifies a deterministic new managed Message: " +
                noveltea::core::json_access::dump(plan_response).substr(0, 600));
    const auto plan = plan_response.at("plan");
    Json preconditions = Json::object();
    for (const auto* target : {"i18n/tracking.yaml", "i18n/orphans.yaml", "i18n/locales/fr.yaml",
                               "i18n/locales/ja.yaml", "i18n/locales/en-GB.yaml"}) {
        if (std::filesystem::is_regular_file(fixture.root / target))
            preconditions[target] =
                noveltea::authoring::exact_source_revision(read(fixture.root / target));
    }
    const auto apply_input =
        Json(Json::object({{"action", "localization-reconcile"},
             {"projectRoot", root},
             {"dryRun", false},
             {"workspaceRevision", workspace_revision},
             {"expectedWorkspaceRevision", workspace_revision},
             {"expectedSourceGeneration", plan_response.at("sourceGeneration")},
             {"expectedFingerprint", plan.at("expectedFingerprint")},
             {"resolutions", Json::object()},
             {"diskPreconditions", preconditions}}));
    auto stale_input = apply_input;
    stale_input["diskPreconditions"]["i18n/tracking.yaml"] = "sha256:stale";
    const auto pre_apply_tracking = read(tracking);
    require(!noveltea::core::json_access::value_or(command(stale_input), "ok", false) && read(tracking) == pre_apply_tracking,
            "Reconciliation cannot commit with an outdated physical tracking revision.");
    auto stale_generation_apply = apply_input;
    stale_generation_apply["expectedSourceGeneration"] = clean_sync.at("sourceGeneration");
    require(!noveltea::core::json_access::value_or(command(stale_generation_apply), "ok", false) &&
                read(tracking) == pre_apply_tracking,
            "Reconciliation rejects caller-supplied workspace revisions without a matching "
            "native physical authoring generation.");
    const auto applied = command(apply_input);
    require(noveltea::core::json_access::value_or(applied, "ok", false) &&
                applied.at("writes") == Json::array({"i18n/tracking.yaml"}) &&
                read(scene) == removed_scene,
            "Native reconciliation persists deterministic Message tracking: " +
                noveltea::core::json_access::dump(applied).substr(0, 700));
    const auto repeated_plan = command(jsoncons::json::object({{"action", "localization-reconcile"},
                                        {"projectRoot", root},
                                        {"workspaceRevision", workspace_revision}}));
    require(noveltea::core::json_access::value_or(repeated_plan, "ok", false) &&
                repeated_plan.at("plan").at("deterministicChanged") == false,
            "Repeated reconciliation leaves unchanged local Message identity stable.");
    for (const auto& family : {"variables", "rooms", "materials", "layouts"}) {
        const auto id = std::string("native-cli-created-") + family;
        const auto path = fixture.root / "records" / family /
                          (family == std::string("layouts") ? id + "/layout.yaml" : id + ".yaml");
        const Json request = Json::object({
            {"action", "entity-create"}, {"projectRoot", root}, {"collection", family}, {"id", id}});
        const auto dry = command(request);
        require(noveltea::core::json_access::value_or(dry, "ok", false) && !std::filesystem::exists(path),
                "Native entity create dry-run does not materialize the new source.");
        auto committing = request;
        committing["dryRun"] = false;
        const auto created = command(committing);
        require(noveltea::core::json_access::value_or(created, "ok", false) && std::filesystem::is_regular_file(path) &&
                    created.at("writes").size() == (family == std::string("layouts") ? 4u : 1u),
                "Native entity create commits its generated source transaction: " + noveltea::core::json_access::dump(created));
        require(!noveltea::core::json_access::value_or(command(committing), "ok", false),
                "Native entity create rejects duplicate physical owner paths.");
        const auto inspected = command(jsoncons::json::object({{"action", "entity-inspect"},
                                        {"projectRoot", root},
                                        {"collection", family},
                                        {"id", id}}));
        require(noveltea::core::json_access::value_or(inspected, "ok", false) && inspected.at("fields").at("record").at("id") == id,
                "New record must reopen under the native schema validator: " +
                    noveltea::core::json_access::dump(inspected).substr(0, 350));
        const auto renamed_id = id + "-renamed";
        const auto renamed_path =
            fixture.root / "records" / family /
            (family == std::string("layouts") ? renamed_id + "/layout.yaml" : renamed_id + ".yaml");
        Json renaming = Json::object({{"action", "entity-rename"},
                      {"projectRoot", root},
                      {"collection", family},
                      {"id", id},
                      {"toId", renamed_id},
                      {"dryRun", false},
                      {"sourceRevision", noveltea::authoring::exact_source_revision(read(path))}});
        const auto renamed = command(renaming);
        require(noveltea::core::json_access::value_or(renamed, "ok", false) && !std::filesystem::exists(path) &&
                    std::filesystem::is_regular_file(renamed_path),
                "Native reference-free identity rename is an atomic transaction: " +
                    noveltea::core::json_access::dump(renamed).substr(0, 500));
        Json deleting = Json::object({{"action", "entity-delete"}, {"projectRoot", root},
                      {"collection", family},      {"id", renamed_id},
                      {"dryRun", false},           {"sourceRevision", "sha256:stale"}});
        require(!noveltea::core::json_access::value_or(command(deleting), "ok", false) &&
                    std::filesystem::is_regular_file(renamed_path),
                "Native structural deletion rejects a stale source revision.");
        deleting["sourceRevision"] = noveltea::authoring::exact_source_revision(read(renamed_path));
        require(noveltea::core::json_access::value_or(command(deleting), "ok", false) && !std::filesystem::exists(renamed_path),
                "Native reference-free deletion commits atomically.");
    }
    const auto lexical_id = std::string("native-possible-probe");
    const auto lexical_path = fixture.root / "records/variables/native-possible-probe.yaml";
    require(noveltea::core::json_access::value_or(command(jsoncons::json::object({{"action", "entity-create"},
                     {"projectRoot", root},
                     {"collection", "variables"},
                     {"id", lexical_id},
                     {"dryRun", false}}))
                , "ok", false),
            "Create lexical reference probe without external dependents.");
    auto room_with_note = read(room_path);
    const auto label_at = room_with_note.find("label: Lifecycle Round Trip\n");
    require(label_at != std::string::npos, "Canonical Room label exists in the fixture.");
    room_with_note.replace(label_at, std::string("label: Lifecycle Round Trip\n").size(),
                           "label: Lifecycle native-possible-probe Round Trip\n");
    room_with_note += "# Keep this unrelated source comment\n";
    {
        std::ofstream out(room_path, std::ios::binary | std::ios::trunc);
        out << room_with_note;
    }
    const Json lexical_delete = Json::object({
        {"action", "entity-delete"},
        {"projectRoot", root},
        {"collection", "variables"},
        {"id", lexical_id},
        {"dryRun", false},
        {"sourceRevision", noveltea::authoring::exact_source_revision(read(lexical_path))}});
    auto prose_only = lexical_delete;
    prose_only["dryRun"] = true;
    require(noveltea::core::json_access::value_or(command(prose_only), "ok", false),
            "Ordinary labels and comments are not Lua reference candidates.");
    const auto with_lua = noveltea::authoring::edit_yaml_source(
        room_with_note,
        {{"/data/lifecycle",
          noveltea::core::json_access::dump(Json(jsoncons::json::object({{"canEnter",
                 jsoncons::json::object({{"kind", "lua-predicate"}, {"source", "return 'native-possible-probe' ~= ''"}})}}))
              ),
          noveltea::authoring::YamlCommentDisposition::Keep, std::nullopt,
          noveltea::authoring::YamlEditOperation::Upsert}});
    require(with_lua.accepted, "Create a registered inline Lua possible-reference source.");
    room_with_note = with_lua.source;
    write(room_path, room_with_note);
    const auto blocked_lexical = command(lexical_delete);
    require(!noveltea::core::json_access::value_or(blocked_lexical, "ok", false) && std::filesystem::is_regular_file(lexical_path),
            "Unacknowledged possible source references prevent structural deletion.");
    auto acknowledged_lexical = lexical_delete;
    acknowledged_lexical["allowPossibleSourceReferences"] = true;
    const auto acknowledged = command(acknowledged_lexical);
    require(noveltea::core::json_access::value_or(acknowledged, "ok", false) &&
                acknowledged.at("possibleSourceReferences").is_array() &&
                !acknowledged.at("possibleSourceReferences").empty() &&
                !std::filesystem::exists(lexical_path) && read(room_path) == room_with_note,
            "Explicit lexical acknowledgement permits a non-destructive, revision-checked "
            "deletion while preserving unrelated source comments: " +
                noveltea::core::json_access::dump(acknowledged).substr(0, 650));

    const std::string exit_room_id = "native-room-reference";
    require(noveltea::core::json_access::value_or(command(jsoncons::json::object({{"action", "entity-create"},
                     {"projectRoot", root},
                     {"collection", "rooms"},
                     {"id", exit_room_id},
                     {"dryRun", false}}))
                , "ok", false),
            "Create Room to certify native semantic reference rewriting.");
    const auto child_path = fixture.root / "records/rooms/room-lifecycle-child.yaml";
    const auto child_original = read(child_path);
    const auto child_at = child_original.find("target: room-lifecycle-roundtrip");
    require(child_at != std::string::npos, "Existing Room exit has a canonical scalar reference.");
    auto child_modified = child_original;
    child_modified.replace(child_at, std::string("target: room-lifecycle-roundtrip").size(),
                           "target: " + exit_room_id);
    {
        std::ofstream out(child_path, std::ios::binary | std::ios::trunc);
        out << child_modified;
    }
    const auto exit_room_path = fixture.root / "records/rooms/native-room-reference.yaml";
    const Json referenced_delete = Json::object({
        {"action", "entity-delete"},
        {"projectRoot", root},
        {"collection", "rooms"},
        {"id", exit_room_id},
        {"dryRun", true},
        {"force", true},
        {"allowPossibleSourceReferences", true},
        {"sourceRevision", noveltea::authoring::exact_source_revision(read(exit_room_path))}});
    require(noveltea::core::json_access::value_or(command(referenced_delete), "ok", false) && read(child_path) == child_modified &&
                std::filesystem::exists(exit_room_path),
            "Native forced deletion dry-run preserves the explicit CLI opt-out of graph repairs.");
    auto safe_delete = referenced_delete;
    safe_delete["force"] = false;
    require(!noveltea::core::json_access::value_or(command(safe_delete), "ok", false) && std::filesystem::exists(exit_room_path),
            "Unforced deletion must still reject a dangling required Room reference.");
    const auto renamed_reference = command(
        jsoncons::json::object({{"action", "entity-rename"},
         {"projectRoot", root},
         {"collection", "rooms"},
         {"id", exit_room_id},
         {"toId", "native-room-renamed"},
         {"dryRun", false},
         {"sourceRevision", noveltea::authoring::exact_source_revision(read(exit_room_path))}}));
    require(noveltea::core::json_access::value_or(renamed_reference, "ok", false) &&
                renamed_reference.at("rewrittenSources") ==
                    Json::array({"records/rooms/room-lifecycle-child.yaml"}) &&
                std::find(renamed_reference.at("writes").array_range().begin(),
                          renamed_reference.at("writes").array_range().end(),
                          "i18n/messages.yaml") != renamed_reference.at("writes").array_range().end() &&
                read(child_path).find("target: native-room-renamed") != std::string::npos &&
                !std::filesystem::exists(exit_room_path) &&
                std::filesystem::is_regular_file(fixture.root /
                                                 "records/rooms/native-room-renamed.yaml"),
            "Native rename atomically rewrites a canonical Room exit target and its owner: " +
                noveltea::core::json_access::dump(renamed_reference).substr(0, 620));
    const auto identities_opened =
        noveltea::authoring::open_yaml_source(read(fixture.root / "i18n/messages.yaml"));
    require(identities_opened.accepted, "Renamed structured Message source remains valid YAML.");
    const auto identities_document = noveltea::core::json_access::parse(identities_opened.source_json).value();
    const auto& identity_map = identities_document.at("structuredMessageIds");
    for (const auto* leaf : {"displayName", "description"}) {
        const auto old_path = "/rooms/" + exit_room_id + "/data/" + leaf;
        const auto new_path = "/rooms/native-room-renamed/data/" + std::string(leaf);
        require(identity_map.contains(new_path) &&
                    identity_map.at(new_path) ==
                        noveltea::authoring::native_localization_structured_message_id(old_path) &&
                    !identity_map.contains(old_path),
                "Structured Message UUIDs are preserved across a semantic Room owner rename.");
    }

    const std::string material_id = "native-material-reference";
    require(noveltea::core::json_access::value_or(command(jsoncons::json::object({{"action", "entity-create"},
                     {"projectRoot", root},
                     {"collection", "materials"},
                     {"id", material_id},
                     {"dryRun", false}}))
                , "ok", false),
            "Create Material for a Room material-application dependency.");
    const auto composition_path = fixture.root / "records/rooms/world-composition.yaml";
    const auto original_composition = read(composition_path);
    const auto original_material = original_composition.find("material: engine2d-draw-contract");
    require(original_material != std::string::npos, "Fixture has a Material application.");
    auto material_reference = original_composition;
    material_reference.replace(original_material,
                               std::string("material: engine2d-draw-contract").size(),
                               "material: " + material_id);
    {
        std::ofstream out(composition_path, std::ios::binary | std::ios::trunc);
        out << material_reference;
    }
    const auto material_path = fixture.root / "records/materials/native-material-reference.yaml";
    const auto rewritten_material = command(
        jsoncons::json::object({{"action", "entity-rename"},
         {"projectRoot", root},
         {"collection", "materials"},
         {"id", material_id},
         {"toId", "native-material-renamed"},
         {"dryRun", false},
         {"sourceRevision", noveltea::authoring::exact_source_revision(read(material_path))}}));
    require(noveltea::core::json_access::value_or(rewritten_material, "ok", false) &&
                rewritten_material.at("rewrittenSources") ==
                    Json::array({"records/rooms/world-composition.yaml"}) &&
                read(composition_path).find("material: native-material-renamed") !=
                    std::string::npos &&
                !std::filesystem::exists(material_path),
            "Native rename recognizes sparse Room Material application references: " +
                noveltea::core::json_access::dump(rewritten_material).substr(0, 620));

    const auto unannotated = noveltea::authoring::edit_yaml_source(
        "data:\n  cast:\n    - id: first\n      character: a\n"
        "    - id: second\n      character: b\n  label: keep\n",
        {{"/data/cast/0", "", noveltea::authoring::YamlCommentDisposition::Keep, std::nullopt,
          noveltea::authoring::YamlEditOperation::Remove}});
    require(unannotated.accepted &&
                unannotated.source.find("    - id: first") == std::string::npos &&
                unannotated.source.find("    - id: second") != std::string::npos &&
                unannotated.source.find("  label: keep") != std::string::npos,
            "Native YAML sequence deletion removes one entire block item, preserving siblings.");
    const auto annotated = noveltea::authoring::edit_yaml_source(
        "data:\n  cast:\n    - id: protected # human context\n      character: a\n"
        "    - id: other\n      character: b\n",
        {{"/data/cast/0", "", noveltea::authoring::YamlCommentDisposition::Keep, std::nullopt,
          noveltea::authoring::YamlEditOperation::Remove}});
    require(!annotated.accepted,
            "Native YAML sequence deletion refuses to silently discard item annotations.");

    const auto original_character = read(fixture.root / "records/characters/pilot-guide.yaml");
    auto cloned_character = original_character;
    const auto original_id = cloned_character.find("id: pilot-guide\n");
    require(original_id == 0, "Character Fixture source starts with its canonical ID.");
    cloned_character.replace(0, std::string("id: pilot-guide").size(), "id: native-cast-target");
    const auto cloned_path = fixture.root / "records/characters/native-cast-target.yaml";
    {
        std::ofstream out(cloned_path, std::ios::binary | std::ios::trunc);
        out << cloned_character;
    }
    const auto cast_room_path = fixture.root / "records/rooms/runtime-workshop.yaml";
    auto cast_room = read(cast_room_path);
    const auto cast_at = cast_room.find("character: pilot-guide");
    require(cast_at != std::string::npos, "Room Fixture contains a canonical cast reference.");
    cast_room.replace(cast_at, std::string("character: pilot-guide").size(),
                      "character: native-cast-target");
    {
        std::ofstream out(cast_room_path, std::ios::binary | std::ios::trunc);
        out << cast_room;
    }
    const auto deleted_cast = command(
        jsoncons::json::object({{"action", "entity-delete"},
         {"projectRoot", root},
         {"collection", "characters"},
         {"id", "native-cast-target"},
         {"dryRun", false},
         {"sourceRevision", noveltea::authoring::exact_source_revision(read(cloned_path))}}));
    require(noveltea::core::json_access::value_or(deleted_cast, "ok", false) &&
                deleted_cast.at("plan").at("writes") ==
                    Json::array({"records/rooms/runtime-workshop.yaml"}) &&
                deleted_cast.at("plan").at("deletes") ==
                    Json::array({"records/characters/native-cast-target.yaml"}) &&
                read(cast_room_path).find("cast: []") != std::string::npos &&
                !std::filesystem::exists(cloned_path),
            "Native Character deletion atomically removes its cast item and source: " +
                noveltea::core::json_access::dump(deleted_cast).substr(0, 600));
    require(noveltea::core::json_access::value_or(command(jsoncons::json::object({{"action", "export-preparation"}, {"projectRoot", root}})), "ok", false),
            "Native Character repair transaction leaves the complete Project valid.");
}
struct SmallAssetFixture {
    std::filesystem::path root;
    explicit SmallAssetFixture(const std::filesystem::path& source)
        : root(std::filesystem::temp_directory_path() /
               ("noveltea-cli-small-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
        const auto small_source =
            std::filesystem::is_directory(source.parent_path() / "spatial-reference-a")
                ? (source.parent_path() / "spatial-reference-a")
                : source;
        std::filesystem::copy(small_source, root, std::filesystem::copy_options::recursive);
        const auto font_source = small_source.parent_path().parent_path().parent_path() /
                                 "engine/assets/system/fonts/LiberationSans.ttf";
        if (std::filesystem::is_regular_file(font_source) &&
            !std::filesystem::exists(root / "assets/fonts/LiberationSans.ttf")) {
            std::filesystem::create_directories(root / "assets/fonts");
            std::filesystem::copy_file(font_source, root / "assets/fonts/LiberationSans.ttf");
            std::filesystem::create_directories(root / "records/assets");
            write(root / "records/assets/liberation.yaml",
                  "id: liberation\n"
                  "label: Liberation Sans\n"
                  "data:\n"
                  "  kind: font\n"
                  "  source:\n"
                  "    type: project-file\n"
                  "    path: assets/fonts/LiberationSans.ttf\n"
                  "  mimeType: font/ttf\n"
                  "  extension: .ttf\n"
                  "  imageMetadata: null\n");
        }
    }
    ~SmallAssetFixture()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
};

void certify_shader_preparation(const std::filesystem::path& source)
{
    SmallAssetFixture fixture(source);
    const auto root = fixture.root.string();
    const auto prepared = command(jsoncons::json::object({{"action", "shader-preparation"}, {"projectRoot", root}}));
    require(noveltea::core::json_access::value_or(prepared, "ok", false) && prepared.at("project").at("materials").is_object() &&
                prepared.at("project").at("prefetchHints") == Json::object() &&
                prepared.at("sourceOverlays").contains("shaders/tint.fs.sc") &&
                prepared.at("referencedAssetIds").is_array() &&
                std::find(prepared.at("referencedAssetIds").array_range().begin(),
                          prepared.at("referencedAssetIds").array_range().end(),
                          Json("green")) != prepared.at("referencedAssetIds").array_range().end() &&
                std::find(prepared.at("referencedAssetIds").array_range().begin(),
                          prepared.at("referencedAssetIds").array_range().end(),
                          Json("white")) != prepared.at("referencedAssetIds").array_range().end() &&
                std::is_sorted(prepared.at("referencedAssetIds").array_range().begin(),
                               prepared.at("referencedAssetIds").array_range().end()) &&
                prepared.at("sourceRevisions").contains("project.yaml") &&
                prepared.at("sourceRevisions").contains("shaders/tint.fs.sc") &&
                prepared.at("sourceRevisions").at("shaders/tint.fs.sc") ==
                    noveltea::authoring::exact_source_revision(
                        prepared.at("sourceOverlays").at("shaders/tint.fs.sc").as<std::string>()),
            "Native shader preparation supplies effective Materials and captured source text: " +
                noveltea::core::json_access::dump(prepared).substr(0, 300));
    const auto generation = prepared.at("sourceGeneration");
    const Json proof = Json::object({{"action", "source-generation-proof"},
                     {"projectRoot", root},
                     {"expectedSourceGeneration", generation}});
    require(noveltea::core::json_access::value_or(command(proof), "ok", false),
            "Unchanged native shader preparation retains source authority.");
    const auto shader_path = fixture.root / "shaders/tint.fs.sc";
    write(shader_path, read(shader_path) + "\n// physical shader race\n");
    require(!noveltea::core::json_access::value_or(command(proof), "ok", false),
            "A physical shader edit revokes native preparation authority.");
    const auto refreshed = command(jsoncons::json::object({{"action", "shader-preparation"}, {"projectRoot", root}}));
    require(noveltea::core::json_access::value_or(refreshed, "ok", false) && refreshed.at("sourceGeneration") != generation &&
                refreshed.at("sourceOverlays").at("shaders/tint.fs.sc") == read(shader_path),
            "A retained native owner captures the new shader generation after an external edit.");
    const auto added = fixture.root / "shaders/native-added.sh";
    write(added, "// new include\n");
    auto refreshed_proof = proof;
    refreshed_proof["expectedSourceGeneration"] = refreshed.at("sourceGeneration");
    require(!noveltea::core::json_access::value_or(command(refreshed_proof), "ok", false),
            "A newly discovered shader source revokes the captured generation.");
}

void certify_validation_exact_asset_boundary(const std::filesystem::path& source)
{
    SmallAssetFixture fixture(source);
    const auto root = fixture.root.string();
    const auto validate = [&]() {
        return disk_validate(jsoncons::json::object({{"action", "validate"}, {"projectRoot", root}}));
    };
    const auto room = fixture.root / "records/rooms/hall.yaml";
    const auto saved_room = read(room);
    const auto label = saved_room.find("label: ");
    require(label != std::string::npos, "Native label change fixture has a Room label");
    const auto label_end = saved_room.find('\n', label);
    auto changed_room = saved_room;
    changed_room.replace(label, label_end - label, "label: Pinned Public Generation");
    const auto init_validation = validate();
    if (!noveltea::core::json_access::value_or(init_validation, "valid", false))
        std::cerr << "Initial public generation invalid: " << noveltea::core::json_access::dump(init_validation) << '\n';
    require(noveltea::core::json_access::value_or(init_validation, "valid", false), "Initial public generation is valid");
    write(room, changed_room);
    const auto changed_label = validate();
#ifdef __linux__
    require(noveltea::core::json_access::value_or(changed_label, "valid", false) &&
                changed_label.at("work").at("recheckedRecords") == 1 &&
                changed_label.at("work").at("endToEnd").at("sourceCaptures") == 1 &&
                changed_label.at("work").at("endToEnd").at("directoryEnumerations") == 0,
            "A changed public Room label reuses one pinned observation for every native stage");
#endif
    write(room, saved_room);
    require(noveltea::core::json_access::value_or(validate(), "valid", false), "Restored Room label is admitted for Asset proofs");
    for (const auto* relative :
         {"assets/images/green.png", "assets/fonts/LiberationSans.ttf", "shaders/tint.fs.sc"}) {
        const auto asset = fixture.root / relative;
        const auto original = read(asset);
        const auto original_time = std::filesystem::last_write_time(asset);
        require(!original.empty(), "Physical proof fixture contains a binary Asset");
        const auto initial = validate();
        require(noveltea::core::json_access::value_or(initial, "ok", false) && noveltea::core::json_access::value_or(initial, "valid", false) &&
                    initial.contains("sourceGeneration"),
                "The native validator publishes a source generation for its consumed inputs");
        const auto proof = Json(Json::object({{"action", "source-generation-proof"},
                                {"projectRoot", root},
                                {"expectedSourceGeneration", initial.at("sourceGeneration")}}));
        const auto final_proof = disk_validate(proof);
        require(noveltea::core::json_access::value_or(final_proof, "ok", false),
                "The native final proof accepts unchanged Project bytes");
#ifdef __linux__
        require(
            final_proof.at("work").at("sourceCaptures") == 0 &&
                final_proof.at("work").at("directoryEnumerations") == 0,
            "Final public proof fences the pinned watcher epoch without another source capture");
#endif

        auto overwritten = original;
        overwritten[overwritten.size() / 2] ^= 1;
        write(asset, overwritten);
        std::filesystem::last_write_time(asset, original_time);
        const auto conflict = disk_validate(proof);
        require(!noveltea::core::json_access::value_or(conflict, "ok", true) && noveltea::core::json_access::value_or(conflict, "kind", std::string{}) == "conflict",
                "An independently triggered post-preparation proof rejects a binary or shader "
                "overwrite even when its size and mtime are restored");

        write(asset, original);
        std::filesystem::last_write_time(asset, original_time);
        const auto recovered = validate();
        require(noveltea::core::json_access::value_or(recovered, "ok", false) && noveltea::core::json_access::value_or(recovered, "valid", false) &&
                    noveltea::core::json_access::value_or(disk_validate(jsoncons::json::object({{"action", "source-generation-proof"},
                                   {"projectRoot", root},
                                   {"expectedSourceGeneration", recovered.at("sourceGeneration")}}))
                        , "ok", false),
                "After a rejected physical conflict, a new Project proof can be established");
    }
}

void certify_deferred_cache_hit_asset_proof(const std::filesystem::path& source)
{
    SmallAssetFixture fixture(source);
    const auto root = fixture.root.string();
    const auto validate = [&]() {
        return disk_validate(jsoncons::json::object({{"action", "validate"}, {"projectRoot", root}}));
    };
    const auto first = validate();
    require(noveltea::core::json_access::value_or(first, "ok", false) && noveltea::core::json_access::value_or(first, "valid", false),
            "Native validation creates a valid exact clean cache for deferred-hit certification");
    // The elected #600 resident writer publishes after its quiet window, not
    // necessarily during the first foreground validation. A graceful owner
    // shutdown flushes that validated generation without a timer or a second
    // competing writer; standalone/editor admission can then prove a real hit.
    noveltea::tooling::release_native_disk_validation_owner();
    const auto cache_path = fixture.root / ".noveltea/cache/authoring/native-clean-current.json";
    const auto cache_bytes = read(cache_path);

    // A standalone/editor consumer has no guaranteed later preparation proof.
    std::string error;
    auto editor = noveltea::authoring::ProjectSession::open(fixture.root, error);
    require(editor != nullptr, "Standalone cache consumer can admit the Project: " + error);
    const auto editor_hit = editor->validate_clean_project();
    require(editor_hit.cache_hit && editor_hit.snapshot.valid &&
                !editor_hit.deferred_exact_revisions,
            "Standalone cache hits retain the immediate independent final Asset proof");

    auto session = noveltea::authoring::ProjectSession::open(fixture.root, error);
    require(session != nullptr, "Deferred cache-hit owner can admit the Project: " + error);
    const auto hit = session->validate_clean_project(true, true);
    require(hit.cache_hit && hit.snapshot.valid && hit.deferred_exact_revisions &&
                noveltea::core::json_access::parse(hit.deferred_resident_json).value().is_object(),
            "Public cache hit retains exact admission revisions and its certified resident "
            "payload for the later generation fence");
    const auto observation = session->observe_sources();
    require(observation.authoritative && observation.unchanged && !observation.full_rescan,
            "Deferred cache-hit owner remains physically authoritative before preparation proof");
    std::map<std::string, std::string> post_revisions;
    (void)native_project_source_generation(*session, fixture.root, true,
                                           "certify-deferred-cache-hit", &post_revisions);
    require(session->publish_deferred_clean_validation(hit, post_revisions) &&
                read(cache_path) == cache_bytes,
            "Matching post-preparation bytes accept the cache hit without republishing it");

    // Mutate a physical Asset *after* cache hydration but *before* the
    // independent generation check, preserving both its size and mtime.
    session = noveltea::authoring::ProjectSession::open(fixture.root, error);
    require(session != nullptr, "Mutation-case cache-hit owner can admit Project: " + error);
    const auto raced = session->validate_clean_project(true, true);
    require(raced.cache_hit && raced.deferred_exact_revisions,
            "Mutation case first admits the cached generation provisionally");
    const auto asset = fixture.root / "assets/fonts/LiberationSans.ttf";
    const auto original = read(asset);
    const auto original_time = std::filesystem::last_write_time(asset);
    auto changed = original;
    require(!changed.empty(), "Deferred Asset race fixture has nonempty bytes");
    changed[changed.size() / 2] ^= 1;
    write(asset, changed);
    std::filesystem::last_write_time(asset, original_time);
    post_revisions.clear();
    (void)native_project_source_generation(*session, fixture.root, false,
                                           "certify-deferred-cache-race", &post_revisions);
    require(!session->publish_deferred_clean_validation(raced, post_revisions) &&
                read(cache_path) == cache_bytes,
            "Restored-size-and-mtime Asset overwrite rejects provisional cache hit and keeps cache "
            "unchanged");

    write(asset, original);
    std::filesystem::last_write_time(asset, original_time);
    require(noveltea::core::json_access::value_or(disk_validate(jsoncons::json::object({{"action", "release"}, {"projectRoot", root}})), "ok", false),
            "A native owner can be released after deferred cache-hit certification");
    const auto restarted = validate();
    require(noveltea::core::json_access::value_or(restarted, "ok", false) && noveltea::core::json_access::value_or(restarted, "valid", false) &&
                noveltea::core::json_access::value_or(restarted, "cacheHit", false) &&
                restarted.at("sourceGeneration") == first.at("sourceGeneration"),
            "Restarted public native owner reuses valid cache with the original exact generation");
}
} // namespace

int main(int argc, char** argv)
{
    // Shutdown validation must run before static teardown.
    struct ReleaseNativeResident {
        ~ReleaseNativeResident() { noveltea::tooling::release_native_disk_validation_owner(); }
    } release_resident;
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--icon-references") {
            certify_icon_references(argv[2]);
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--owner-session-smoke") {
            certify_owner_session_reuse();
            std::cout << "Native CLI owner session certification passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--invalid-manifest-cli") {
            certify_invalid_manifest_boundary(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--owner-defaults") {
            certify_owner_default_stripping(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--asset-import") {
            certify_asset_import(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--shader-preparation") {
            certify_shader_preparation(argv[2]);
            std::cout << "Native pinned shader preparation certification passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--validation-generation") {
            certify_validation_exact_asset_boundary(argv[2]);
            certify_deferred_cache_hit_asset_proof(argv[2]);
            std::cout << "Native public validation generation certification passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--public-text-stage") {
            certify_public_text_stage(argv[2]);
            std::cout << "Public Feature Lab Lua/RML/RCSS stage certification passed.\n";
            return 0;
        }
        // Test-only direct adapter seam for real two-root mutation comparison.
        // This is not linked into the installed production CLI command parser.
        if (argc == 3 && std::string_view(argv[1]) == "--request-file") {
            const auto result = command(noveltea::core::json_access::parse(read(argv[2])).value());
            std::cout << noveltea::core::json_access::dump(result) << '\n';
            return noveltea::core::json_access::value_or(result, "ok", false) ? 0 : 1;
        }
        if (argc == 4 && std::string_view(argv[2]) == "--dump-localization-view") {
            const auto result = command(
                jsoncons::json::object({{"action", "localization-view"}, {"projectRoot", argv[1]}, {"locale", argv[3]}}));
            std::cout << noveltea::core::json_access::dump(result) << '\n';
            return noveltea::core::json_access::value_or(result, "ok", false) ? 0 : 1;
        }
        require(argc == 2, "Expected one Project fixture root.");
        certify(argv[1]);
        certify_shader_preparation(argv[1]);
        std::cout << "Native CLI Project certification passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
