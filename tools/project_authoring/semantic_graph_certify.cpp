#include "room_session.hpp"
#include "validation_work_instrumentation.hpp"

#include <jsoncons/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

namespace {
using Json = jsoncons::ojson;
using noveltea::authoring::ProjectSession;
using noveltea::authoring::RoomPatch;

void require(bool condition, std::string_view why)
{
    if (!condition)
        throw std::runtime_error(std::string(why));
}

struct Fixture {
    std::filesystem::path root;
    explicit Fixture(const std::filesystem::path& source)
    {
        root = std::filesystem::temp_directory_path() /
               ("noveltea-graph-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::copy(source, root, std::filesystem::copy_options::recursive);
    }
    ~Fixture()
    {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
};

Json query(ProjectSession& project, std::uint64_t revision)
{
    return Json::parse(project.semantic_graph(revision));
}

Json graph_body(Json graph)
{
    for (const char* field : {"mode", "workingRevision", "graphGeneration"})
        graph.erase(field);
    return graph;
}

std::string canonical_key(std::string_view field, const Json& item)
{
    if (field == "nodes")
        return item.at("keyText").as<std::string>();
    if (field == "edges")
        return item.at("id").as<std::string>();
    if (field == "diagnostics")
        return item.at("path").as<std::string>() + "|" + item.at("code").as<std::string>() + "|" +
               item.at("message").as<std::string>();
    return item.at("sourceUrl").as<std::string>() + "|" + item.at("ownerPath").as<std::string>() +
           "|" + item.at("target").to_string() + "|" +
           std::to_string(item.at("line").as<std::size_t>()) + "|" +
           std::to_string(item.at("column").as<std::size_t>()) + "|" +
           item.at("classification").as<std::string>();
}

Json apply_delta(Json full, const Json& delta)
{
    require(delta.at("mode") == "delta" &&
                full.at("graphGeneration") == delta.at("baseGraphGeneration"),
            "Expected a delta bound to the prior native graph generation.");
    for (const auto* field : {"workingRevision", "graphGeneration", "complete", "incompleteOwners"})
        full[field] = delta.at(field);
    for (const auto* field : {"nodes", "edges", "occurrences", "diagnostics"}) {
        struct KeyedEntry {
            std::string key;
            std::string serialized;
            Json value;
        };
        std::multimap<std::string, KeyedEntry> by_serialized;
        for (const auto& item : full.at(field).array_range()) {
            auto serialized = item.to_string();
            auto key = canonical_key(field, item);
            by_serialized.emplace(serialized, KeyedEntry{std::move(key), serialized, item});
        }
        for (const auto& item : delta.at(field).at("removed").array_range()) {
            const auto serialized = item.to_string();
            const auto found = by_serialized.find(serialized);
            require(found != by_serialized.end(),
                    "Delta removed evidence absent from the previous graph.");
            by_serialized.erase(found);
        }
        for (const auto& item : delta.at(field).at("added").array_range()) {
            auto serialized = item.to_string();
            auto key = canonical_key(field, item);
            by_serialized.emplace(serialized, KeyedEntry{std::move(key), serialized, item});
        }
        std::vector<KeyedEntry> entries;
        entries.reserve(by_serialized.size());
        for (auto& [_, entry] : by_serialized)
            entries.push_back(std::move(entry));
        std::sort(entries.begin(), entries.end(), [](const KeyedEntry& a, const KeyedEntry& b) {
            return a.key != b.key ? a.key < b.key : a.serialized < b.serialized;
        });
        full[field] = Json::array();
        for (auto& entry : entries)
            full[field].push_back(std::move(entry.value));
    }
    for (const auto* field : {"sourceRevisions", "textSourceRevisions", "sourceOwners"}) {
        std::map<std::string, Json> entries;
        for (const auto& item : full.at(field).object_range())
            entries.emplace(item.key(), item.value());
        for (const auto& item : delta.at(field).at("removed").array_range())
            require(entries.erase(item.as<std::string>()) == 1, "Delta removed an absent source.");
        for (const auto& item : delta.at(field).at("upserted").object_range())
            entries.insert_or_assign(item.key(), item.value());
        full[field] = Json::object();
        for (auto& [key, value] : entries)
            full[field][key] = std::move(value);
    }
    return full;
}

std::filesystem::path minimal_fixture_path(const std::filesystem::path& source)
{
    const auto candidate = source.parent_path().parent_path().parent_path() /
                           "editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project";
    return std::filesystem::is_directory(candidate) ? candidate : source;
}

void benchmark_cached_graph(const std::filesystem::path& source, std::size_t count)
{
    Fixture fixture(source);
    const auto stages = fixture.root / "records/stages";
    std::filesystem::create_directories(stages);
    std::size_t existing = 0;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(fixture.root / "records"))
        if (entry.is_regular_file() && entry.path().extension() == ".yaml")
            ++existing;
    require(existing <= count, "Graph benchmark needs at least the fixture record count.");
    for (std::size_t i = existing; i < count; ++i) {
        const auto id = "graph-bench-" + std::to_string(i);
        std::ofstream(stages / (id + ".yaml"))
            << "id: " << id
            << "\nlabel: Graph benchmark\ndata:\n"
               "  space: world-3d\n  nodes:\n"
               "    - id: camera\n      camera:\n        projection: perspective-3d\n"
               "    - id: box\n      mesh:\n        primitive: box\n";
    }
    std::string error;
    auto project = ProjectSession::open(fixture.root, error);
    require(project != nullptr, "Could not open native graph benchmark: " + error);
    const auto baseline = project->semantic_graph(0);
    std::vector<double> samples;
    noveltea::authoring::ValidationWorkCounters work;
    {
        noveltea::authoring::ScopedValidationWork measured(work);
        for (std::size_t i = 0; i < 55; ++i) {
            const auto start = std::chrono::steady_clock::now();
            const auto full = project->semantic_graph(0);
            const auto duration = std::chrono::steady_clock::now() - start;
            require(full == baseline, "Warm native full reply changed serialized bytes.");
            if (i >= 5)
                samples.push_back(std::chrono::duration<double, std::milli>(duration).count());
        }
    }
    if constexpr (noveltea::authoring::validation_counters_enabled)
        require(work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() == 0 &&
                    work.get<noveltea::authoring::WorkCounter::GraphRecordContributions>() == 0 &&
                    work.get<noveltea::authoring::WorkCounter::GraphTextContributions>() == 0,
                "Native exact-revision benchmark reconstructed graph contributors.");
    std::sort(samples.begin(), samples.end());
    std::cout << count << " records; " << baseline.size() << " bytes; "
              << "50 warm samples; cached C++ full query p95 "
              << samples[(samples.size() * 95 + 99) / 100 - 1] << " ms\n";
}
} // namespace

int main(int argc, char** argv)
{
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--focused-room-stage-cast") {
            std::string error;
            auto session = ProjectSession::open_editor(argv[2], error);
            require(session != nullptr, "Cannot open focused Room project: " + error);
            const auto focused = session->prepare_focused_working(session->working_revision(),
                                                                  "room", "runtime-workshop");
            require(focused.accepted, "Focused Room rejected: " + focused.error);
            const auto project = Json::parse(focused.project_json);
            const auto& character = project.at("characters").at("pilot-guide").at("data");
            bool smile = false;
            for (const auto& expression : character.at("expressions").array_range())
                smile |= expression.at("id").as<std::string>() == "smile";
            require(smile && focused.owners.contains("characters/pilot-guide"),
                    "Focused Room must retain full Stage-cast Character presentation.");
            std::cout << "Focused Room Stage-cast closure passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--focused-stage") {
            Fixture fixture(argv[2]);
            std::string error;
            auto session = ProjectSession::open_editor(fixture.root, error);
            require(session != nullptr, "Cannot open focused fixture: " + error);
            const auto prepare = [&] {
                return session->prepare_focused_working(session->working_revision(), "stage",
                                                        "layered");
            };
            auto focused = prepare();
            require(focused.accepted, "Focused Stage rejected: " + focused.error);
            const auto missing = session->prepare_focused_working(session->working_revision(),
                                                                  "stage", "not-a-stage");
            require(!missing.accepted &&
                        missing.error.find("does not exist") != std::string::npos &&
                        missing.project_json.empty(),
                    "Missing focused subject must return an admission diagnostic");
            const auto unknown_locale = session->prepare_focused_working(
                session->working_revision(), "stage", "layered", "unknown");
            require(!unknown_locale.accepted &&
                        unknown_locale.error == "Unknown focused locale: unknown" &&
                        unknown_locale.project_json.empty(),
                    "Unknown focused locale must return an admission diagnostic");
            require(prepare().accepted, "Rejected locale must not poison the focused session");
            const auto project = Json::parse(focused.project_json);
            std::string admitted_owners;
            for (const auto& owner : focused.owners)
                admitted_owners += " " + owner;
            require(focused.graph_generation.has_value() &&
                        focused.owners.contains("stages/layered") &&
                        focused.owners.contains("compositions/layers") &&
                        focused.owners.contains("compositions/tile") &&
                        focused.owners.contains("materials/tint") &&
                        focused.owners.contains("assets/red") &&
                        !focused.owners.contains("stages/layered-pan") &&
                        !focused.owners.contains("rooms/hall"),
                    "Focused closure omitted a dependency or included an unrelated owner:" +
                        admitted_owners);
            std::ifstream image(fixture.root / "assets/images/red.png", std::ios::binary);
            const std::string image_bytes{std::istreambuf_iterator<char>(image),
                                          std::istreambuf_iterator<char>()};
            require(project.at("stages").size() == 1 && project.at("compositions").size() == 2 &&
                        focused.source_revisions.at("assets/images/red.png") ==
                            noveltea::authoring::exact_source_revision(image_bytes) &&
                        focused.source_revisions.contains("shaders/tint.fs.sc") &&
                        focused.source_revisions.contains("records/rooms/hall.yaml") &&
                        !focused.source_revisions.contains("records/stages/layered-pan.yaml"),
                    "Focused closure did not pin exact physical sources.");
            const auto revision = session->working_revision();
            require(session
                        ->patch(revision, {{RoomPatch::Operation::Replace, "/stages/layered/label",
                                            R"("Working Stage")"}})
                        .accepted,
                    "Cannot edit focused Stage.");
            require(!session->prepare_focused_working(revision, "stage", "layered").accepted,
                    "Stale focused preparation must fail.");
            focused = prepare();
            require(focused.accepted &&
                        Json::parse(focused.project_json).at("stages").at("layered").at("label") ==
                            "Working Stage",
                    "Focused preparation lost working edits: " + focused.error);
            session.reset();
            std::ofstream(fixture.root / "records/stages/layered-pan.yaml", std::ios::trunc)
                << "broken: [\n";
            session = ProjectSession::open_editor(fixture.root, error);
            require(session != nullptr, "Cannot open scoped-invalid fixture: " + error);
            focused = prepare();
            require(focused.accepted,
                    "Unrelated malformed Stage blocked focused root: " + focused.error);
            session.reset();
            std::filesystem::remove(fixture.root / "assets/images/red.png");
            session = ProjectSession::open_editor(fixture.root, error);
            require(session != nullptr, "Cannot open missing Asset fixture: " + error);
            require(!prepare().accepted, "Missing mandatory image must fail focused admission.");
            std::filesystem::copy_file(std::filesystem::path(argv[2]) / "assets/images/red.png",
                                       fixture.root / "assets/images/red.png");
            session.reset();
            std::ofstream(fixture.root / "records/compositions/tile.yaml", std::ios::trunc)
                << "broken: [\n";
            session = ProjectSession::open_editor(fixture.root, error);
            require(session != nullptr, "Cannot open invalid dependency fixture: " + error);
            require(!prepare().accepted, "Malformed mandatory Composition must fail admission.");
            std::cout << "Focused Stage source closure certification passed.\n";
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--benchmark") {
            benchmark_cached_graph(argv[2], std::stoull(argv[3]));
            return 0;
        }
        require(argc == 2, "Usage: noveltea-semantic-graph-certify <fixture>");
        Fixture fixture(argv[1]);
        // Explicit, reference-independent oracle: the fixture includes a
        // valid Map and a source recognizer witness so the populated record
        // families and all three evidence classes can be exercised without
        // invoking the retired TypeScript Project engine.
        std::filesystem::create_directories(fixture.root / "records/maps");
        std::ofstream(fixture.root / "records/maps/graph-oracle.yaml")
            << "id: graph-oracle\nlabel: Graph oracle\ndata:\n"
               "  locations:\n    - id: origin\n      room: active-text\n"
               "  connections: []\n";
        std::ofstream(fixture.root / "records/scripts/graph-oracle.yaml")
            << "id: graph-oracle\nlabel: Graph source oracle\ndata:\n"
               "  source:\n    kind: project-file\n    path: scripts/graph-oracle.lua\n";
        std::ofstream(fixture.root / "scripts/graph-oracle.lua")
            << "local message = Text.msg(\"lab.greeting\")\n"
            << "-- import(\"notice-board-hooks\") is a comment, never recognized\n"
            << "local import_id = import(\"feature-lab-bootstrap\")\n"
            << "hooks.register(\"room\", \"active-text\", \"enter\", "
               "\"notice-board-hooks\")\n"
            << "hooks.register(\"stage\", \"resolve\", \"shared\", "
               "\"notice-board-hooks\", \"resolve\")\n"
            << "local current = noveltea.project.room(\"active-text\")\n"
            << "local title = Game.prop(\"board-title\")\n"
            << "local not_a_query = 'world-composition-enabled'\n"
            << "local missing = import(\"missing-script-oracle\")\n"
            << "local text = 'import(\"notice-board-hooks\")'\n";
        std::string error;
        auto project = ProjectSession::open(fixture.root, error);
        require(project != nullptr, "Cannot open graph fixture: " + error);
        const auto base = query(*project, 0);
        require(base.at("mode") == "full", "Initial native graph requires a full snapshot.");
        const auto base_generation = base.at("graphGeneration").as<std::uint64_t>();
        const auto unchanged = Json::parse(project->semantic_graph(0, base_generation));
        require(unchanged.at("mode") == "unchanged" &&
                    unchanged.at("graphGeneration") == base_generation &&
                    !unchanged.contains("nodes") && !unchanged.contains("occurrences"),
                "Known native generation must not resend graph arrays.");
        require(base.at("workingRevision") == 0, "Native graph lost working revision.");
        require(base.at("sourceRevisions").contains("project.yaml"),
                "Native graph requires an exact project source proof.");
        require(base.at("nodes").size() > 25, "Native graph must enumerate real Project records.");
        require(base.at("edges").size() > 10, "Native graph must preserve structural references.");
        std::set<std::string> collections;
        bool found_room = false, found_layout = false, found_trait = false, found_nested = false,
             found_message = false;
        for (const auto& node : base.at("nodes").array_range()) {
            const auto& key = node.at("key");
            const auto kind = key.at("kind").as<std::string>();
            if (kind == "record")
                collections.insert(key.at("collection").as<std::string>());
            found_room |= kind == "record" && key.at("collection") == "rooms";
            found_layout |= kind == "record" && key.at("collection") == "layouts";
            found_trait |= kind == "trait-definition";
            found_nested |= kind == "nested";
            found_message |= kind == "localization-message";
        }
        require(found_room && found_layout && found_trait && found_nested && found_message,
                "Native graph omitted record, trait, localized or nested identities.");
        const std::set<std::string> expected_collections{
            "animations",   "archetypes", "assets", "characters", "dialogues",     "interactables",
            "interactions", "layouts",    "maps",   "materials",  "motion-tracks", "rooms",
            "scenes",       "scripts",    "stages", "tests",      "variables",     "verbs"};
        require(collections == expected_collections,
                "Native graph must enumerate every populated fixture record collection, "
                "including Stages and Motion Tracks.");
        bool room_asset = false, room_asset_repair = false, cursor = false;
        bool linked_stylesheet = false, linked_template = false, imported_module = false;
        bool focused_variable = false, lexical_variable_edge = false;
        bool static_stage_mount = false, literal_stage_mount = false, computed_stage_mount = false;
        for (const auto& edge : base.at("edges").array_range()) {
            room_asset |= edge.at("role") == "stage-visual" &&
                          edge.at("source").at("kind") == "record" &&
                          edge.at("source").at("collection") == "rooms" &&
                          edge.at("target").at("kind") == "record" &&
                          edge.at("target").at("collection") == "assets";
            if (edge.at("role") == "stage-visual" && edge.at("source").at("kind") == "record" &&
                edge.at("source").at("collection") == "rooms" &&
                edge.at("target").at("collection") == "assets") {
                const auto source = edge.at("sourcePath").as<std::string>();
                // A Stage Visual image is required by its discriminated union.
                // Do not propose the retired nullable background repair.
                room_asset_repair |= edge.at("repair").at("kind") == "blocked" &&
                                     source.find("/data/stages/") != std::string::npos;
            }
            cursor |= edge.at("role") == "source-recognized-reference";
            const auto source_edge = edge.at("role") == "source-recognized-reference";
            const auto source_owner = edge.at("source");
            const auto target = edge.at("target");
            const auto has_facet = [&](std::string_view facet) {
                for (const auto& value : edge.at("facets").array_range())
                    if (value == facet)
                        return true;
                return false;
            };
            if (target.at("kind") == "record" && target.at("collection") == "stages" &&
                target.at("id") == "session-overlay-witness" && has_facet("resource")) {
                static_stage_mount |= edge.at("role") == "stage-mount";
                literal_stage_mount |= edge.at("role") == "lua-recognized-reference";
                computed_stage_mount |= edge.at("role") == "lua-explicit-reference";
            }
            if (source_edge && source_owner.at("kind") == "record" &&
                source_owner.at("collection") == "layouts" &&
                source_owner.at("id") == "flow-counter" && target.at("kind") == "record" &&
                target.at("collection") == "assets") {
                const auto stylesheet = target.at("id") == "counter-shared-style";
                const auto templated = target.at("id") == "counter-template";
                linked_stylesheet |= stylesheet && has_facet("resource") &&
                                     has_facet("preview-ui") && !has_facet("reference-integrity") &&
                                     !has_facet("validation");
                linked_template |= templated && has_facet("resource") && !has_facet("validation");
            }
            if (edge.at("role") == "lua-recognized-reference" &&
                source_owner.at("kind") == "record" && source_owner.at("collection") == "scripts" &&
                source_owner.at("id") == "graph-oracle" && target.at("kind") == "record" &&
                target.at("collection") == "scripts" &&
                target.at("id") == "feature-lab-bootstrap") {
                imported_module |=
                    has_facet("runtime-only") && has_facet("resource") &&
                    !has_facet("validation") &&
                    edge.at("targetImpactPaths")[0] == "/scripts/feature-lab-bootstrap/data/source";
            }
            if (source_owner.at("kind") == "record" && source_owner.at("collection") == "scripts" &&
                source_owner.at("id") == "graph-oracle" && target.at("kind") == "record" &&
                target.at("collection") == "variables" && has_facet("preview-ui")) {
                lexical_variable_edge |= target.at("id") == "world-composition-enabled";
                if (target.at("id") == "board-title") {
                    const auto& paths = edge.at("targetImpactPaths");
                    focused_variable |=
                        std::find(paths.array_range().begin(), paths.array_range().end(),
                                  Json("/variables/board-title/data/value")) !=
                            paths.array_range().end() &&
                        !has_facet("validation") && !has_facet("resource");
                }
            }
        }
        require(room_asset, "Native YAML scalar Asset roles are not indexed.");
        require(static_stage_mount && literal_stage_mount && computed_stage_mount,
                "Static, literal Lua, and explicitly declared computed Stage mounts must have "
                "resource dependency edges.");
        require(room_asset_repair,
                "Required inline Stage Visual references must reject unsafe automatic repair.");
        require(linked_stylesheet && linked_template && imported_module,
                "Physical stylesheet/template and Lua import edges have targeted resource/preview "
                "purposes without semantic validation dependencies");
        require(focused_variable && !lexical_variable_edge,
                "Focused query impact consumes Variable values, not unrelated lexical literals.");
        {
            auto dynamic = ProjectSession::open_editor(fixture.root, error);
            require(dynamic != nullptr, error);
            const auto patched = dynamic->patch(
                0,
                {{RoomPatch::Operation::Replace, "/rooms/active-text/data/description",
                  R"json({"markup":"plain","source":{"kind":"lua-expression","source":"local key = 'board-' .. 'title'; return Game.prop(key)","additionalDependencies":{"targets":[{"kind":"record","collection":"variables","id":"board-title"},{"kind":"property-value","owner":{"kind":"room","id":"layout-counter"},"propertyId":"panel-label"}]}}})json"}});
            require(patched.accepted, "Explicit focused Lua dependency working edit failed");
            const auto graph = query(*dynamic, 1);
            bool variable = false, property = false;
            for (const auto& edge : graph.at("edges").array_range()) {
                if (edge.at("role") != "lua-explicit-reference" ||
                    edge.at("source").at("id") != "active-text")
                    continue;
                const auto& paths = edge.at("targetImpactPaths");
                const auto& facets = edge.at("facets");
                require(std::find(facets.array_range().begin(), facets.array_range().end(),
                                  Json("preview-ui")) != facets.array_range().end(),
                        "Explicit query must be a focused preview dependency");
                variable |= std::find(paths.array_range().begin(), paths.array_range().end(),
                                      Json("/variables/board-title/data/value")) !=
                            paths.array_range().end();
                property |= std::find(paths.array_range().begin(), paths.array_range().end(),
                                      Json("/rooms/layout-counter/localProperties")) !=
                            paths.array_range().end();
            }
            require(variable && property,
                    "Explicit computed Variable/property lookups must observe their values");
        }
        const auto& style_owners = base.at("sourceOwners").at("assets/ui/shared.rcss");
        require(std::find(style_owners.array_range().begin(), style_owners.array_range().end(),
                          Json("/assets/counter-shared-style")) !=
                        style_owners.array_range().end() &&
                    std::find(style_owners.array_range().begin(), style_owners.array_range().end(),
                              Json("/layouts/flow-counter")) != style_owners.array_range().end(),
                "Native source proof must expose the Asset and dependent Layout ownership");
        bool lexical = false, exact = false, recognized_import = false, recognized_hook = false,
             recognized_stage_hook = false, recognized_room = false, false_comment = false,
             recognized_cursor = false;
        for (const auto& item : base.at("occurrences").array_range()) {
            lexical |= item.at("classification") == "possible-lexical";
            recognized_cursor |=
                item.contains("recognizedBy") &&
                item.at("recognizedBy") == "native.rcss-named-cursor" &&
                item.at("value") == "lab-marked" &&
                item.at("sourceUrl") == "project:/records/layouts/cursor-control-board/layout.rml";
            if (item.at("sourceUrl") == "project:/scripts/graph-oracle.lua" &&
                item.contains("recognizedBy")) {
                const auto by = item.at("recognizedBy").as<std::string>();
                recognized_import |= by == "noveltea.script-module-import" &&
                                     item.at("value") == "feature-lab-bootstrap";
                recognized_hook |=
                    by == "noveltea.room-hook-module" && item.at("value") == "notice-board-hooks";
                recognized_stage_hook |=
                    by == "noveltea.stage-hook-module" && item.at("value") == "notice-board-hooks";
                recognized_room |=
                    by == "noveltea.gameplay-identity" && item.at("value") == "active-text";
                false_comment |= by == "noveltea.script-module-import" &&
                                 item.at("value") == "notice-board-hooks";
            }
            if (item.at("classification") == "exact-rewriteable" &&
                item.at("sourceUrl") == "project:/scripts/graph-oracle.lua" &&
                item.at("value") == "lab.greeting") {
                require(item.contains("rewriteRange") &&
                            item.at("rewriteRange").at("expectedText") == "\"lab.greeting\"" &&
                            item.at("line") == 1 && item.at("column").as<std::size_t>() > 0,
                        "Native exact source range/position is not safe to rewrite.");
                exact = true;
            }
        }
        require(lexical && exact, "Native source query needs possible and exact rewrite evidence.");
        require(recognized_stage_hook, "Stage resolve handler must be a Script Module dependency.");
        require(recognized_import && recognized_hook && recognized_room && recognized_cursor &&
                    !false_comment,
                "Native token recognizers: import=" + std::to_string(recognized_import) + " hook=" +
                    std::to_string(recognized_hook) + " room=" + std::to_string(recognized_room) +
                    " cursor=" + std::to_string(recognized_cursor) +
                    " false_comment=" + std::to_string(false_comment));
        bool missing_target = false;
        for (const auto& item : base.at("diagnostics").array_range())
            missing_target |= item.at("code") == "native.graph.missing_target" &&
                              item.at("path") == "/scripts/graph-oracle";
        require(missing_target,
                "Typed missing Script target must remain explicit native graph evidence.");
        require(query(*project, 0).to_string() == base.to_string(),
                "Native graph ordering must be deterministic.");
        noveltea::authoring::ValidationWorkCounters graph_work;
        {
            noveltea::authoring::ScopedValidationWork measured(graph_work);
            require(query(*project, 0).to_string() == base.to_string(),
                    "Warm graph evidence must retain exact native occurrences.");
        }
        require(graph_work.get<noveltea::authoring::WorkCounter::ParsedLua>() == 0 &&
                    graph_work.get<noveltea::authoring::WorkCounter::ParsedRml>() == 0 &&
                    graph_work.get<noveltea::authoring::WorkCounter::ParsedRcss>() == 0,
                "Graph requests reuse source-recognizer tokens instead of a second analysis pass.");
        if constexpr (noveltea::authoring::validation_counters_enabled)
            require(
                graph_work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() == 0 &&
                    graph_work.get<noveltea::authoring::WorkCounter::GraphRecordContributions>() ==
                        0 &&
                    graph_work.get<noveltea::authoring::WorkCounter::GraphTextContributions>() == 0,
                "Exact-revision queries must not reconstruct graph contributions.");

        auto incremental = ProjectSession::open(fixture.root, error);
        auto cold = ProjectSession::open(fixture.root, error);
        require(incremental && cold, "Could not open incremental graph certification sessions.");
        auto previous = query(*incremental, 0);
        const auto compare_delta = [&](std::uint64_t revision) {
            const auto known = previous.at("graphGeneration").as<std::uint64_t>();
            const auto proof = incremental->semantic_graph_proof(revision);
            require(proof.generation && *proof.generation == known + 1,
                    "A graph-changing command must publish exactly one new generation.");
            const auto delta = Json::parse(incremental->semantic_graph(revision, known));
            previous = apply_delta(std::move(previous), delta);
            const auto full = query(*incremental, revision);
            if (previous.at("sourceOwners") != full.at("sourceOwners")) {
                for (const auto& field : previous.at("sourceOwners").object_range())
                    if (!full.at("sourceOwners").contains(field.key()) ||
                        full.at("sourceOwners").at(field.key()) != field.value())
                        std::cerr << "delta source owner " << field.key() << ": "
                                  << field.value().to_string() << "\n";
                for (const auto& field : full.at("sourceOwners").object_range())
                    if (!previous.at("sourceOwners").contains(field.key()) ||
                        previous.at("sourceOwners").at(field.key()) != field.value())
                        std::cerr << "full source owner " << field.key() << ": "
                                  << field.value().to_string() << "\n";
            }
            for (const auto& field : full.object_range())
                require(previous.at(field.key()) == field.value(),
                        "Delta differs at revision " + std::to_string(revision) + " field " +
                            std::string(field.key()));
            require(previous.to_string() == full.to_string(),
                    "Delta serialization differs at revision " + std::to_string(revision));
        };
        noveltea::authoring::ValidationWorkCounters inspection_work;
        {
            noveltea::authoring::ScopedValidationWork measured(inspection_work);
            for (const auto* owner : {"rooms/active-text", "scenes/localized-story", "traits",
                                      "i18n/messages.yaml", "i18n/project.yaml"})
                require(incremental->inspect_record(owner).accepted,
                        std::string("Could not inspect graph-equivalent owner: ") + owner);
            require(Json::parse(incremental->semantic_graph(
                                    0, previous.at("graphGeneration").as<std::uint64_t>()))
                            .at("mode") == "unchanged",
                    "Equivalent inspection changed graph generation.");
        }
        if constexpr (noveltea::authoring::validation_counters_enabled)
            require(
                inspection_work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() == 0 &&
                    inspection_work
                            .get<noveltea::authoring::WorkCounter::GraphRecordContributions>() ==
                        0 &&
                    inspection_work
                            .get<noveltea::authoring::WorkCounter::GraphTextContributions>() == 0,
                "Equivalent inspections must not reconstruct graph contributions.");
        const std::vector<std::vector<RoomPatch>> changes{
            {{RoomPatch::Operation::Replace, "/maps/graph-oracle/label",
              R"("Renamed graph oracle")"}},
            {{RoomPatch::Operation::Replace, "/maps/graph-oracle/data/locations/0/room",
              R"("missing-room-oracle")"}},
            {{RoomPatch::Operation::Replace, "/rooms/active-text/label", "42"}},
        };
        std::uint64_t changed_revision = 0;
        for (const auto& patches : changes) {
            require(incremental->patch(changed_revision, patches).accepted &&
                        cold->patch(changed_revision, patches).accepted,
                    "Could not apply graph-changing certification patch.");
            compare_delta(++changed_revision);
        }
        const auto script_path = "scripts/graph-oracle.lua";
        const std::string shifted_source = "\n\nlocal message = Text.msg(\"lab.greeting\")\n"
                                           "local possible = 'graph-new-oracle'\n";
        noveltea::authoring::ValidationWorkCounters source_graph_work;
        {
            noveltea::authoring::ScopedValidationWork measured(source_graph_work);
            require(incremental->stage_text_source(changed_revision, script_path, shifted_source)
                        .accepted,
                    "Could not shift native source occurrence coordinates.");
            compare_delta(changed_revision + 1);
        }
        require(cold->stage_text_source(changed_revision, script_path, shifted_source).accepted,
                "Could not stage the cold source edit.");
        ++changed_revision;
        if constexpr (noveltea::authoring::validation_counters_enabled)
            require(
                source_graph_work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() ==
                        0 &&
                    source_graph_work
                            .get<noveltea::authoring::WorkCounter::GraphRecordContributions>() ==
                        0 &&
                    source_graph_work
                            .get<noveltea::authoring::WorkCounter::GraphTextContributions>() == 1,
                "A single admitted text edit must project only its own source contribution.");
        const auto incremental_patch = [&](const std::vector<RoomPatch>& patches,
                                           std::string_view name) {
            noveltea::authoring::ValidationWorkCounters measured_work;
            {
                noveltea::authoring::ScopedValidationWork measured(measured_work);
                const auto result = incremental->patch(changed_revision, patches);
                require(result.accepted, std::string(name) + ": " + result.error);
                compare_delta(changed_revision + 1);
            }
            require(cold->patch(changed_revision, patches).accepted,
                    std::string("Cold patch rejected: ") + std::string(name));
            ++changed_revision;
            if constexpr (noveltea::authoring::validation_counters_enabled)
                require(
                    measured_work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() == 0,
                    std::string("Unexpected full graph assembly: ") + std::string(name));
        };
        incremental_patch(
            {{RoomPatch::Operation::Add, "/maps/graph-new-oracle",
              R"({"id":"graph-new-oracle","label":"New lexical target","data":{"locations":[{"id":"origin","room":"active-text"}],"connections":[]}})"}},
            "create lexical target");
        require(std::any_of(previous.at("occurrences").array_range().begin(),
                            previous.at("occurrences").array_range().end(),
                            [](const Json& item) {
                                return item.at("value") == "graph-new-oracle" &&
                                       item.at("classification") == "possible-lexical";
                            }),
                "New record identity must bind existing lexical candidates.");
        incremental_patch({{RoomPatch::Operation::Remove, "/maps/graph-new-oracle", ""}},
                          "delete lexical target");
        require(
            std::none_of(previous.at("occurrences").array_range().begin(),
                         previous.at("occurrences").array_range().end(),
                         [](const Json& item) { return item.at("value") == "graph-new-oracle"; }),
            "Deleted record identity must revoke existing lexical candidates.");
        incremental_patch(
            {{RoomPatch::Operation::Remove,
              "/localization/translations/fr/25700000-0000-4000-8000-000000000001", ""}},
            "remove translation realization");
        incremental_patch({{RoomPatch::Operation::Replace,
                            "/scenes/localized-story/data/events/1/text/source/source",
                            R"json("\nreturn Text.msg('lab.greeting', {name='Ada'})")json"}},
                          "shift inline source");
        incremental_patch({{RoomPatch::Operation::Replace,
                            "/localization/messages/25700000-0000-4000-8000-000000000001/key",
                            R"("lab.renamed-greeting")"}},
                          "rename named message");
        incremental_patch({{RoomPatch::Operation::Remove, "/maps/graph-oracle", ""}},
                          "delete saved structural owner");
        incremental_patch({{RoomPatch::Operation::Replace, "/scripts/graph-oracle/data/source/path",
                            R"("scripts/feature-lab-bootstrap.lua")"}},
                          "retarget a physical source to an already shared path");
        require(previous.at("sourceOwners").at("scripts/feature-lab-bootstrap.lua").size() >= 2 &&
                    !previous.at("sourceOwners").contains("scripts/graph-oracle.lua"),
                "Retargeting must replace the old source ownership.");
        incremental_patch({{RoomPatch::Operation::Replace, "/scripts/graph-oracle/data/source/path",
                            R"("scripts/graph-oracle.lua")"}},
                          "restore the original physical source");
        incremental_patch(
            {{RoomPatch::Operation::Replace, "/scenes/localized-story/label", R"("Mixed edit")"},
             {RoomPatch::Operation::Replace, "/scenes/localized-story/data/events/0/source",
              R"json("local room = noveltea.project.room('active-text')")json"},
             {RoomPatch::Operation::Replace,
              "/scenes/localized-story/data/events/1/text/source/source",
              R"json("return Text.msg('lab.read')")json"}},
            "mixed structural and multiple inline edits");
        incremental_patch({{RoomPatch::Operation::Remove, "/scripts/graph-oracle", ""}},
                          "delete a source-owning record");
        incremental_patch(
            {{RoomPatch::Operation::Replace, "/assets/counter-shared-style/data/source/path",
              R"("assets/ui/counter.rcss")"}},
            "retarget Asset-backed Layout sources");
        require(!previous.at("sourceOwners").contains("assets/ui/shared.rcss") &&
                    previous.at("sourceOwners").at("assets/ui/counter.rcss").size() > 5,
                "Asset retargeting must update dependent Layout ownership.");
        incremental_patch(
            {{RoomPatch::Operation::Replace, "/assets/counter-shared-style/data/source/path",
              R"("assets/ui/shared.rcss")"}},
            "restore the Asset-backed Layout source");
        incremental_patch(
            {{RoomPatch::Operation::Add, "/traits/graph-trait",
              R"({"id":"graph-trait","label":"Graph trait","description":"","ownerKinds":["interactable"],"properties":[]})"}},
            "add a Trait identity");
        incremental_patch({{RoomPatch::Operation::Remove, "/traits/graph-trait", ""}},
                          "remove a Trait identity");
        incremental_patch({{RoomPatch::Operation::Remove, "/localization/locales/ja", ""}},
                          "remove configured locale realizations");
        incremental_patch(
            {{RoomPatch::Operation::Replace,
              "/localization/messages/25700000-0000-4000-8000-000000000001/key",
              R"("lab.compound-greeting")"},
             {RoomPatch::Operation::Replace,
              "/scenes/localized-story/data/events/1/text/source/source",
              R"json("\nreturn Text.msg('lab.compound-greeting', {name='Ada'})")json"},
             {RoomPatch::Operation::Replace, "/scenes/localized-story/label", R"("Compound edit")"},
             {RoomPatch::Operation::Replace, "/project/name", R"("Compound project")"},
             {RoomPatch::Operation::Add, "/traits/graph-trait",
              R"({"id":"graph-trait","label":"Graph trait","description":"","ownerKinds":["interactable"],"properties":[]})"}},
            "atomic cross-layer manifest, trait, catalog, and record edit");
        incremental_patch(
            {{RoomPatch::Operation::Replace,
              "/localization/messages/25700000-0000-4000-8000-000000000001/key", "42"}},
            "invalidate a localization catalog owner");
        require(!previous.at("complete").as<bool>() &&
                    std::find(previous.at("incompleteOwners").array_range().begin(),
                              previous.at("incompleteOwners").array_range().end(),
                              Json("i18n/messages.yaml")) !=
                        previous.at("incompleteOwners").array_range().end(),
                "Invalid catalog must carry native incomplete-owner evidence.");
        incremental_patch({{RoomPatch::Operation::Replace,
                            "/localization/messages/25700000-0000-4000-8000-000000000001/key",
                            R"("lab.compound-greeting")"}},
                          "repair a localization catalog owner");
        const auto cold_graph = graph_body(query(*cold, changed_revision));
        const auto resident_graph = graph_body(previous);
        for (const auto& field : cold_graph.object_range()) {
            if (resident_graph.at(field.key()) == field.value())
                continue;
            if (field.value().is_array()) {
                const auto& actual = resident_graph.at(field.key());
                for (const auto& item : field.value().array_range())
                    if (std::find(actual.array_range().begin(), actual.array_range().end(), item) ==
                        actual.array_range().end())
                        std::cerr << "cold only: " << item.to_string() << "\n";
                for (const auto& item : actual.array_range())
                    if (std::find(field.value().array_range().begin(),
                                  field.value().array_range().end(),
                                  item) == field.value().array_range().end())
                        std::cerr << "resident only: " << item.to_string() << "\n";
            } else {
                std::cerr << "cold: " << field.value().to_string() << "\n"
                          << "resident: " << resident_graph.at(field.key()).to_string() << "\n";
            }
            throw std::runtime_error("Cold rebuild differs in " + std::string(field.key()));
        }
        require(resident_graph.to_string() == cold_graph.to_string(),
                "Native incremental graph differs from a cold rebuild serialization.");
        require(Json::parse(incremental->semantic_graph(changed_revision, 999999)).at("mode") ==
                    "full",
                "Unknown native graph generation requires a full snapshot.");
        noveltea::authoring::ValidationWorkCounters scalar_work;
        noveltea::authoring::RoomSessionResult edit;
        {
            noveltea::authoring::ScopedValidationWork measured(scalar_work);
            edit = project->patch(
                0, {{RoomPatch::Operation::Replace, "/project/name", R"("Graph certification")"}});
            require(Json::parse(project->semantic_graph(1, base_generation)).at("mode") ==
                        "unchanged",
                    "Manifest scalar edit must retain exact graph generation.");
        }
        if constexpr (noveltea::authoring::validation_counters_enabled)
            require(
                scalar_work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() == 0 &&
                    scalar_work.get<noveltea::authoring::WorkCounter::GraphTextContributions>() ==
                        0,
                "A manifest scalar edit must not reconstruct unrelated graph evidence.");
        require(edit.accepted, "Could not mutate dirty native Project working revision.");
        bool stale = false;
        try {
            query(*project, 0);
        } catch (const std::exception&) {
            stale = true;
        }
        require(stale, "Native graph accepted stale dirty working revision.");
        const auto dirty = query(*project, 1);
        require(dirty.at("graphGeneration") == base_generation,
                "A manifest name edit without semantic graph changes must retain generation.");
        require(dirty.at("workingRevision") == 1,
                "Dirty native graph did not bind the updated revision.");
        const auto again = project->patch(
            1, {{RoomPatch::Operation::Replace, "/project/name", R"("Graph revision two")"}});
        require(again.accepted, "Second working revision did not advance.");
        bool out_of_order = false;
        try {
            query(*project, 1);
        } catch (const std::exception&) {
            out_of_order = true;
        }
        require(out_of_order, "Out-of-order native graph revision was accepted.");
        const auto manifest = fixture.root / "project.yaml";
        std::ifstream in(manifest, std::ios::binary);
        std::string bytes{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
        in.close();
        std::ofstream out(manifest, std::ios::binary | std::ios::trunc);
        out << bytes << "# external graph invalidation\n";
        out.close();
        bool external = false;
        try {
            query(*project, 2);
        } catch (const std::exception&) {
            external = true;
        }
        require(external, "Native graph accepted externally stale Project source.");
        Fixture external_fixture(argv[1]);
        auto external_project = ProjectSession::open(external_fixture.root, error);
        require(external_project && external_project->inspect_record("rooms/active-text").accepted,
                "Cannot inspect external graph certification owner.");
        const auto external_base = query(*external_project, 0);
        const auto external_path = external_fixture.root / "records/rooms/active-text.yaml";
        std::ifstream external_input(external_path);
        std::string external_bytes{std::istreambuf_iterator<char>{external_input}, {}};
        external_input.close();
        const auto label_start = external_bytes.find("label: ");
        require(label_start != std::string::npos, "Expected fixture Room label.");
        const auto label_end = external_bytes.find('\n', label_start);
        external_bytes.replace(label_start, label_end - label_start, "label: Changed on disk");
        std::ofstream(external_path, std::ios::trunc) << external_bytes;
        external_project->observe_sources();
        bool stale_owner = false;
        try {
            query(*external_project, 0);
        } catch (const std::exception&) {
            stale_owner = true;
        }
        require(stale_owner, "Native graph mixed a stale inspected owner with new disk proof.");
        noveltea::authoring::ValidationWorkCounters external_work;
        noveltea::authoring::RoomSessionResult reconciled;
        Json external_updated;
        {
            noveltea::authoring::ScopedValidationWork measured(external_work);
            reconciled = external_project->reconcile_owner("rooms/active-text");
            require(reconciled.accepted, "Could not reconcile external graph owner.");
            const auto delta = Json::parse(external_project->semantic_graph(
                reconciled.snapshot.working_revision,
                external_base.at("graphGeneration").as<std::uint64_t>()));
            external_updated = apply_delta(external_base, delta);
            require(external_updated.to_string() ==
                        query(*external_project, reconciled.snapshot.working_revision).to_string(),
                    "External delta must reconstruct the exact resident graph.");
        }
        if constexpr (noveltea::authoring::validation_counters_enabled)
            require(
                external_work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() == 0 &&
                    external_work
                            .get<noveltea::authoring::WorkCounter::GraphRecordContributions>() == 1,
                "An observed reconciled Room edit must update only its record contribution.");
        require(reconciled.accepted, "Could not reconcile external graph owner.");
        external_project->source_watch_coverage_lost();
        external_project->observe_sources();
        const auto resynced = Json::parse(external_project->semantic_graph(
            reconciled.snapshot.working_revision,
            external_base.at("graphGeneration").as<std::uint64_t>()));
        require(resynced.at("mode") == "full",
                "Watcher discontinuity requires full graph evidence.");
        auto reopened = ProjectSession::open(external_fixture.root, error);
        require(reopened &&
                    graph_body(resynced).to_string() == graph_body(query(*reopened, 0)).to_string(),
                "Resynchronized graph must equal a cold external-source rebuild.");
        auto external_text = ProjectSession::open(external_fixture.root, error);
        require(external_text != nullptr, "Cannot open external text certification session.");
        auto text_base = query(*external_text, 0);
        for (const char* path :
             {"scripts/notice-board-hooks.lua", "assets/ui/counter.rml", "assets/ui/shared.rcss"}) {
            std::ifstream input(external_fixture.root / path, std::ios::binary);
            const std::string bytes{std::istreambuf_iterator<char>{input}, {}};
            input.close();
            std::ofstream(external_fixture.root / path, std::ios::binary | std::ios::trunc)
                << "\n"
                << bytes;
            external_text->observe_sources();
            noveltea::authoring::ValidationWorkCounters text_work;
            {
                noveltea::authoring::ScopedValidationWork measured(text_work);
                const auto delta = Json::parse(external_text->semantic_graph(
                    0, text_base.at("graphGeneration").as<std::uint64_t>()));
                text_base = apply_delta(std::move(text_base), delta);
                require(text_base.to_string() == query(*external_text, 0).to_string(),
                        std::string("External source delta differs: ") + path);
            }
            if constexpr (noveltea::authoring::validation_counters_enabled)
                require(
                    text_work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() == 0 &&
                        text_work.get<noveltea::authoring::WorkCounter::GraphTextContributions>() ==
                            1,
                    std::string("External text edit must only project its own contribution: ") +
                        path);
        }
        const auto catalog_path = external_fixture.root / "i18n/messages.yaml";
        std::ifstream catalog_input(catalog_path);
        std::string catalog_bytes{std::istreambuf_iterator<char>{catalog_input}, {}};
        catalog_input.close();
        const auto greeting = catalog_bytes.find("key: lab.greeting");
        require(greeting != std::string::npos, "Expected a named-message fixture.");
        catalog_bytes.replace(greeting, sizeof("key: lab.greeting") - 1,
                              "key: lab.external-greeting");
        std::ofstream(catalog_path, std::ios::trunc) << catalog_bytes;
        external_text->observe_sources();
        noveltea::authoring::ValidationWorkCounters catalog_work;
        {
            noveltea::authoring::ScopedValidationWork measured(catalog_work);
            const auto delta = Json::parse(external_text->semantic_graph(
                0, text_base.at("graphGeneration").as<std::uint64_t>()));
            text_base = apply_delta(std::move(text_base), delta);
            require(text_base.to_string() == query(*external_text, 0).to_string(),
                    "External catalog delta differs from full graph.");
        }
        if constexpr (noveltea::authoring::validation_counters_enabled)
            require(
                catalog_work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() == 0 &&
                    catalog_work
                            .get<noveltea::authoring::WorkCounter::GraphRecordContributions>() == 0,
                "External catalog edit must not reconstruct record contributors.");
        // One observed batch changes a record, a catalog and a source that
        // uses the new catalog key. Rebind the final source once, not to an
        // intermediate graph in which the key or owner is missing.
        const auto new_key = catalog_bytes.find("key: lab.external-greeting");
        require(new_key != std::string::npos, "Expected updated catalog key.");
        catalog_bytes.replace(new_key, sizeof("key: lab.external-greeting") - 1,
                              "key: lab.external-compound");
        std::ofstream(catalog_path, std::ios::trunc) << catalog_bytes;
        const auto changed_script = external_fixture.root / "scripts/notice-board-hooks.lua";
        std::ifstream script_input(changed_script);
        const std::string script_bytes{std::istreambuf_iterator<char>{script_input}, {}};
        script_input.close();
        std::ofstream(changed_script, std::ios::trunc)
            << "local compound = Text.msg('lab.external-compound', {name='Ada'})\n"
            << script_bytes;
        const auto external_script_owner =
            external_fixture.root / "records/scripts/notice-board-hooks.yaml";
        std::ifstream record_input(external_script_owner);
        std::string record_bytes{std::istreambuf_iterator<char>{record_input}, {}};
        record_input.close();
        const auto record_label = record_bytes.find("label: ");
        require(record_label != std::string::npos, "Expected Script label.");
        record_bytes.replace(record_label, record_bytes.find('\n', record_label) - record_label,
                             "label: External compound script");
        std::ofstream(external_script_owner, std::ios::trunc) << record_bytes;
        external_text->observe_sources();
        noveltea::authoring::ValidationWorkCounters compound_work;
        {
            noveltea::authoring::ScopedValidationWork measured(compound_work);
            const auto generation = text_base.at("graphGeneration").as<std::uint64_t>();
            const auto delta = Json::parse(external_text->semantic_graph(0, generation));
            require(delta.at("graphGeneration") == generation + 1,
                    "Compound external delta must advance exactly one generation.");
            text_base = apply_delta(std::move(text_base), delta);
            require(text_base.to_string() == query(*external_text, 0).to_string(),
                    "Compound external delta must reconstruct the exact resident graph.");
        }
        if constexpr (noveltea::authoring::validation_counters_enabled)
            require(
                compound_work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() == 0 &&
                    compound_work
                            .get<noveltea::authoring::WorkCounter::GraphRecordContributions>() ==
                        1 &&
                    compound_work.get<noveltea::authoring::WorkCounter::GraphTextContributions>() ==
                        1,
                "Compound external edits must project only affected contributors.");
        auto cold_compound = ProjectSession::open(external_fixture.root, error);
        require(cold_compound && graph_body(text_base).to_string() ==
                                     graph_body(query(*cold_compound, 0)).to_string(),
                "Compound external delta must equal a cold graph.");
        // A structurally representable but invalid dirty sibling must not
        // erase unrelated dependency evidence; mutation preflight will reject
        // the incomplete graph instead. Isolated graph invariants below use
        // the minimal Project fixture instead of copying all of Feature Lab.
        const auto minimal = minimal_fixture_path(argv[1]);
        const bool using_minimal = minimal != std::filesystem::path(argv[1]);
        const std::string target_room = using_minimal ? "start" : "active-text";
        Fixture invalid_fixture(minimal);
        auto invalid = ProjectSession::open(invalid_fixture.root, error);
        require(invalid != nullptr, "Could not open invalid-sibling native fixture.");
        const auto invalid_edit = invalid->patch(
            0, {{RoomPatch::Operation::Replace, "/rooms/" + target_room + "/label", "42"}});
        require(invalid_edit.accepted, "Invalid sibling must remain a dirty native working value.");
        const auto invalid_graph = query(*invalid, 1);
        require(!invalid_graph.at("complete").as<bool>() && invalid_graph.at("nodes").size() > 5,
                "Invalid dirty owner must mark incomplete while preserving other graph nodes.");
        require(invalid_graph.at("incompleteOwners").size() == 1 &&
                    invalid_graph.at("incompleteOwners")[0] == "rooms/" + target_room,
                "An invalid dirty record must not mark the independently valid Project manifest "
                "incomplete.");
        Fixture scoped_fixture(minimal);
        std::ofstream(scoped_fixture.root / ("records/rooms/" + target_room + ".yaml"),
                      std::ios::trunc)
            << "id: " << target_room << "\nbroken: [\n";
        auto scoped = ProjectSession::open_editor(scoped_fixture.root, error);
        require(scoped != nullptr, "Could not open scoped graph fixture: " + error);
        const auto scoped_base = query(*scoped, 0);
        require(!scoped_base.at("complete").as<bool>(),
                "Scoped graph must retain malformed disk-owner evidence.");
        const auto scoped_generation = scoped_base.at("graphGeneration").as<std::uint64_t>();
        noveltea::authoring::ValidationWorkCounters scoped_work;
        {
            noveltea::authoring::ScopedValidationWork measured(scoped_work);
            require(scoped
                        ->patch(0, {{RoomPatch::Operation::Replace, "/project/name",
                                     R"("Independent scoped edit")"}})
                        .accepted,
                    "An unrelated edit must remain possible under scoped physical proof.");
            require(Json::parse(scoped->semantic_graph(1, scoped_generation)).at("mode") ==
                        "unchanged",
                    "An unrelated scalar edit cannot change the incomplete graph.");
        }
        if constexpr (noveltea::authoring::validation_counters_enabled)
            require(
                scoped_work.get<noveltea::authoring::WorkCounter::GraphFullAssemblies>() == 0 &&
                    scoped_work.get<noveltea::authoring::WorkCounter::GraphRecordContributions>() ==
                        0 &&
                    scoped_work.get<noveltea::authoring::WorkCounter::GraphTextContributions>() ==
                        0,
                "Scoped scalar edit must not reconstruct an incomplete graph.");

        // Two Script records can refer to the same physical text. A literal
        // recognized in that shared file has precise source provenance but
        // must be manual, never an automatically rewriteable owner mutation.
        Fixture shared(minimal);
        if (using_minimal) {
            std::ofstream(shared.root / "i18n/messages.yaml", std::ios::trunc)
                << "messages:\n"
                << "  25700000-0000-4000-8000-000000000001:\n"
                << "    arguments:\n"
                << "      name: string\n"
                << "    key: lab.greeting\n"
                << "    kind: named\n"
                << "    source: Hello, {name}!\n"
                << "structuredMessageIds: {}\n";
        }
        std::ofstream(shared.root / "scripts/graph-shared.lua")
            << "local message = Text.msg(\"lab.greeting\")\n";
        for (const char* id : {"graph-shared-a", "graph-shared-b"}) {
            std::ofstream(shared.root / (std::string("records/scripts/") + id + ".yaml"))
                << "id: " << id << "\nlabel: " << id
                << "\ndata:\n  source:\n"
                   "    kind: project-file\n    path: scripts/graph-shared.lua\n";
        }
        auto shared_project = ProjectSession::open(shared.root, error);
        require(shared_project != nullptr, "Cannot admit shared source fixture: " + error);
        const auto shared_graph = query(*shared_project, 0);
        std::set<std::string> shared_owners;
        for (const auto& occurrence : shared_graph.at("occurrences").array_range())
            if (occurrence.at("sourceUrl") == "project:/scripts/graph-shared.lua" &&
                occurrence.at("classification") == "exact-manual")
                shared_owners.insert(occurrence.at("ownerPath").as<std::string>());
        require(shared_owners.size() == 2,
                "Native graph must retain both owners and disallow shared source auto-rewrite.");

        // Import cycles must stay finite and resource-only, while a missing
        // target identity is still indexed for removal/restoration/rename.
        Fixture cycle(minimal);
        const auto script_record = [&](std::string_view id, std::string_view source) {
            std::ofstream(cycle.root / ("records/scripts/" + std::string(id) + ".yaml"))
                << "id: " << id << "\nlabel: " << id
                << "\ndata:\n  source:\n    kind: project-file\n    path: " << source << "\n";
        };
        script_record("graph-cycle-a", "scripts/graph-cycle-a.lua");
        script_record("graph-cycle-b", "scripts/graph-cycle-b.lua");
        std::ofstream(cycle.root / "scripts/graph-cycle-a.lua")
            << "import(\"graph-cycle-b\")\n"
               "import(\"graph-cycle-missing\")\n"
               "import(dynamic_name)\n"
               "-- import(\"graph-cycle-false\")\n";
        std::ofstream(cycle.root / "scripts/graph-cycle-b.lua") << "import(\"graph-cycle-a\")\n";
        const auto inspect_cycle = [&](const Json& evidence, bool resolved) {
            bool forward = false, backward = false, unresolved = false, dynamic = false;
            for (const auto& edge : evidence.at("edges").array_range()) {
                if (edge.at("role") != "lua-recognized-reference")
                    continue;
                const auto from = edge.at("source").at("id");
                const auto to = edge.at("target").at("id");
                forward |= from == "graph-cycle-a" && to == "graph-cycle-b";
                backward |= from == "graph-cycle-b" && to == "graph-cycle-a";
                dynamic |= to == "dynamic_name" || to == "graph-cycle-false";
                require(std::none_of(edge.at("facets").array_range().begin(),
                                     edge.at("facets").array_range().end(),
                                     [](const Json& facet) { return facet == "validation"; }),
                        "Lua dependency cycle cannot become a semantic validation cascade");
            }
            for (const auto& diag : evidence.at("diagnostics").array_range())
                unresolved |= diag.at("code") == "native.graph.missing_target" &&
                              diag.at("path") == "/scripts/graph-cycle-a";
            require(forward && backward && !dynamic && unresolved != resolved,
                    "Cycle and missing/static/dynamic Script evidence must remain targeted");
            require(evidence.at("sourceOwners").at("scripts/graph-cycle-a.lua")[0] ==
                        "/scripts/graph-cycle-a",
                    "Native source owner attribution must match the imported Script record");
        };
        auto cycle_project = ProjectSession::open(cycle.root, error);
        require(cycle_project != nullptr, "Cyclic import fixture opens: " + error);
        inspect_cycle(query(*cycle_project, 0), false);
        script_record("graph-cycle-missing", "scripts/graph-cycle-missing.lua");
        std::ofstream(cycle.root / "scripts/graph-cycle-missing.lua") << "return {}\n";
        cycle_project = ProjectSession::open(cycle.root, error);
        require(cycle_project != nullptr, "Restored Script fixture opens: " + error);
        inspect_cycle(query(*cycle_project, 0), true);
        std::filesystem::remove(cycle.root / "records/scripts/graph-cycle-missing.yaml");
        script_record("graph-cycle-renamed", "scripts/graph-cycle-missing.lua");
        cycle_project = ProjectSession::open(cycle.root, error);
        require(cycle_project != nullptr, "Renamed Script fixture opens: " + error);
        inspect_cycle(query(*cycle_project, 0), false);
        std::cout << "Native graph record/trait/nested, revision and physical proof certified\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
