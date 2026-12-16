#include "native_focused_preview_preparation.hpp"
#include <noveltea/core/json_access.hpp>
#include "native_focused_room_projection.hpp"
#include "native_authoring_messages.hpp"
#include "pseudo_localization.hpp"
#include "source_authority.hpp"
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/editor_runtime_protocol.hpp>
#include <noveltea/core/prepared_model_codec.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace noveltea;

void require(bool condition, std::string message)
{
    if (!condition)
        throw std::runtime_error(std::move(message));
}

struct Fixture {
    fs::path directory =
        fs::temp_directory_path() /
        ("noveltea-focused-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Fixture(const fs::path& source)
    {
        fs::create_directory(directory);
        fs::permissions(directory, fs::perms::owner_all, fs::perm_options::replace);
        fs::copy(source, directory / "project", fs::copy_options::recursive);
        fs::create_directory(directory / "private");
    }
    ~Fixture()
    {
        std::error_code ignored;
        fs::remove_all(directory, ignored);
    }
};
} // namespace

int main(int argc, char** argv)
{
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--model-package-admission") {
            // Exercise the actual exported ZIP through the ordinary player
            // bootstrap boundary, not a synthetic manifest or mocked loader.
            const auto request = noveltea::core::json_access::parse(std::cin).value();
            const auto read = [](const fs::path& path) {
                std::ifstream stream(path, std::ios::binary);
                require(bool(stream), "Could not read " + path.string());
                return std::string{std::istreambuf_iterator<char>(stream),
                                   std::istreambuf_iterator<char>()};
            };
            const auto bytes = read(argv[2]);
            const auto package = std::as_bytes(std::span(bytes));
            const auto features = request.at("features").as<std::vector<std::string>>();
            const auto config =
                noveltea::core::json_access::dump(jsoncons::json(jsoncons::json::object(
                    {{"format", "noveltea.player-config"},
                     {"formatVersion", 1},
                     {"displayName", "Model Reference"},
                     {"applicationId", "org.noveltea.model-reference"},
                     {"saveNamespace", "org.noveltea.model-reference"},
                     {"versionName", "0.1.0"},
                     {"package", jsoncons::json::object({{"path", "fixture.ntpkg"},
                                                         {"sha256", core::sha256_hex(package)}})},
                     {"capabilities", jsoncons::json::array()},
                     {"display", jsoncons::json::object(
                                     {{"referenceResolution",
                                       jsoncons::json::object({{"width", 1280}, {"height", 720}})},
                                      {"worldRasterPolicy", "capped"},
                                      {"barColor", "#000000"}})},
                     {"accessibility",
                      jsoncons::json::object(
                          {{"uiScale", jsoncons::json::object(
                                           {{"enabled", true}, {"minimum", 1}, {"maximum", 2}})},
                           {"textScale",
                            jsoncons::json::object(
                                {{"enabled", true}, {"minimum", 1}, {"maximum", 2}})}})}})));
            const auto admit = [&](const std::vector<std::string>& available) {
                return core::verify_player_config_and_package_view(config, package, {}, available);
            };
            const auto admitted = admit(features);
            for (const auto& diagnostic : admitted.diagnostics)
                std::cerr << diagnostic.path << ": " << diagnostic.message << '\n';
            require(admitted.success(), "Actual package rejected with its required features.");
            for (const std::string feature : {"model-3d", "model-3d-ozz"}) {
                if (std::ranges::find(features, feature) == features.end())
                    continue;
                auto available = features;
                std::erase(available, feature);
                const auto rejected = admit(available);
                require(!rejected.success() &&
                            std::ranges::any_of(
                                rejected.diagnostics,
                                [&](const auto& d) {
                                    return d.category ==
                                               core::PlayerBootstrapError::PackageContent &&
                                           d.path == "/package/required_features" &&
                                           d.message.find(feature) != std::string::npos;
                                }),
                        "Missing " + feature + " did not fail closed at package admission.");
            }
            if (request.contains("preparedModel")) {
                const auto source = read(request.at("preparedModel").as<std::string>());
                const auto artifact = std::as_bytes(std::span(source));
                const auto decoded = core::decode_prepared_model(artifact);
                require(bool(decoded), "Exported Prepared Model cannot be decoded.");
                require(!core::decode_prepared_model(artifact.first(artifact.size() - 1)),
                        "Truncated exported Prepared Model was admitted.");
                const auto& clips = decoded.value().clips;
                require(!clips.empty(), "Animated package did not contain Ozz clips.");
                // The Prepared Model can have a humanoid/VRM tail after its
                // length-prefixed Ozz clips. Locate the actual clip payload
                // instead of assuming it ends at the artifact boundary.
                const auto& clip = clips.back();
                require(!clip.empty(), "Invalid embedded clip length.");
                const auto found =
                    std::search(artifact.begin(), artifact.end(), clip.begin(), clip.end());
                require(found != artifact.end(), "Prepared Model clip payload missing.");
                const auto offset = static_cast<std::size_t>(found - artifact.begin());
                std::vector<std::byte> corrupt(artifact.begin(), artifact.end());
                corrupt[offset] ^= std::byte{0xff};
                require(!core::decode_prepared_model(corrupt),
                        "Outer-valid corrupt Ozz clip was admitted.");
            }
            std::cout
                << "Model Reference actual package admission and negative feature gates passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--model-texture-journal") {
            Fixture fixture(fs::canonical(argv[2]));
            const auto root = fixture.directory / "project";
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            const auto model_owner = "assets/" + request.at("assetId").as<std::string>();
            const auto image_record = request.at("image");
            const auto image_owner = "assets/" + image_record.at("id").as<std::string>();
            const auto image_path =
                image_record.at("data").at("source").at("path").as<std::string>();
            const auto binding_path = "/" + model_owner + "/data/modelBindings";
            const auto model_file = root / ("records/" + model_owner + ".yaml");
            const auto image_file = root / ("records/" + image_owner + ".yaml");
            const auto staged =
                ".noveltea/native-asset-import/123e4567-e89b-12d3-a456-426614174000";
            const auto read = [](const fs::path& file) {
                std::ifstream stream(file, std::ios::binary);
                require(bool(stream), "Could not read " + file.string());
                return std::string(std::istreambuf_iterator<char>(stream), {});
            };
            const auto original_model = read(model_file);
            const auto bytes = read(request.at("extractedFile").as<std::string>());
            fs::create_directories((root / staged).parent_path());
            std::ofstream(root / staged, std::ios::binary).write(bytes.data(), bytes.size());
            std::string error;
            auto project = authoring::ProjectSession::open_editor(root, error);
            require(project != nullptr, error);
            require(project->inspect_record(model_owner).accepted, "Model record not admitted.");
            const auto source = noveltea::core::json_access::parse(
                                    project->record_snapshots().at(model_owner).source_json)
                                    .value();
            const auto& data = source.at("data");
            const auto had_bindings = data.contains("modelBindings");
            const auto original_bindings = noveltea::core::json_access::value_or(
                data, "modelBindings", jsoncons::json(jsoncons::json::array()));
            auto bindings = original_bindings;
            bindings.push_back(request.at("binding"));
            using Operation = authoring::RoomPatch::Operation;
            const std::vector<authoring::RoomPatch> forward{
                {Operation::Add, "/" + image_owner,
                 noveltea::core::json_access::dump(image_record)},
                {had_bindings ? Operation::Replace : Operation::Add, binding_path,
                 noveltea::core::json_access::dump(bindings)},
            };
            const std::vector<authoring::RoomPatch> inverse{
                {had_bindings ? Operation::Replace : Operation::Remove, binding_path,
                 had_bindings ? noveltea::core::json_access::dump(original_bindings) : ""},
                {Operation::Remove, "/" + image_owner, ""},
            };
            const std::vector<std::string> owners{model_owner, image_owner};
            const auto edit = [&](const std::vector<authoring::RoomPatch>& patches) {
                const auto edited = project->patch(project->snapshot().working_revision, patches);
                require(edited.accepted, edited.error);
            };
            const auto save = [&](const authoring::ProjectAssetTransition& transition) {
                return project->save_owners(project->snapshot().working_revision, owners, false,
                                            authoring::TransactionDecision::KeepComments, {}, {},
                                            transition);
            };
            edit(forward);
            authoring::ProjectAssetTransition publish;
            publish.kind = authoring::ProjectAssetTransition::Kind::Publish;
            publish.publications.push_back(
                {image_path, staged, authoring::exact_source_revision(bytes)});
            auto stale = publish;
            stale.publications.front().source_revision =
                "xxh3-128:00000000000000000000000000000000";
            require(!save(stale).accepted && read(model_file) == original_model &&
                        !fs::exists(image_file) && !fs::exists(root / image_path) &&
                        read(root / staged) == bytes,
                    "Rejected extraction must leave both records and the binary unchanged.");
            const auto saved = save(publish);
            require(saved.accepted, saved.error);
            require(fs::exists(image_file) && read(model_file) != original_model &&
                        read(root / image_path) == bytes && !fs::exists(root / staged),
                    "Extraction must publish both records and exact bytes.");
            edit(inverse);
            authoring::ProjectAssetTransition trash;
            trash.paths = {image_path};
            const auto undone = save(trash);
            require(undone.accepted && undone.asset_trash_moves.size() == 1, undone.error);
            const auto trash_path = root / undone.asset_trash_moves.front().second;
            require(!fs::exists(image_file) && !fs::exists(root / image_path) &&
                        read(trash_path) == bytes,
                    "Undo must remove the image record and binary together.");
            const auto reverted = noveltea::core::json_access::parse(
                                      project->record_snapshots().at(model_owner).source_json)
                                      .value();
            require(noveltea::core::json_access::value_or(
                        reverted.at("data"), "modelBindings",
                        jsoncons::json(jsoncons::json::array())) == original_bindings,
                    "Undo must restore the original bindings.");
            edit(forward);
            authoring::ProjectAssetTransition restore;
            restore.kind = authoring::ProjectAssetTransition::Kind::Restore;
            restore.moves = undone.asset_trash_moves;
            const auto reverted_yaml = read(model_file);
            auto wrong_restore = restore;
            wrong_restore.moves.front().second += ".invalid";
            require(!save(wrong_restore).accepted && read(model_file) == reverted_yaml &&
                        !fs::exists(image_file) && !fs::exists(root / image_path) &&
                        read(trash_path) == bytes,
                    "Invalid restore identity must not publish either owner or consume trash.");
            const auto redone = save(restore);
            require(redone.accepted && fs::exists(image_file) && !fs::exists(trash_path) &&
                        read(root / image_path) == bytes,
                    "Redo must restore exact bytes and both records: " + redone.error);
            const auto restored = noveltea::core::json_access::parse(
                                      project->record_snapshots().at(model_owner).normalized_json)
                                      .value();
            require(restored.at("data").at("modelBindings") == bindings,
                    "Redo must restore the binding key and image reference: " +
                        noveltea::core::json_access::dump(restored.at("data").at("modelBindings")) +
                        " expected " + noveltea::core::json_access::dump(bindings));
            std::cout << "{\"ok\":true}";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--detached-document-witness") {
            // A normalized, already-detached test fixture. Source-admission
            // itself is exercised by the real ProjectSession witnesses below.
            const auto root = fs::canonical(argv[2]);
            const auto private_root = root / "private";
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            authoring::ProjectSession::FocusedWorkingPreparation snapshot;
            snapshot.accepted = true;
            snapshot.graph_generation = 1;
            snapshot.project_json = noveltea::core::json_access::dump(request.at("project"));
            snapshot.locale = request.at("locale").as<std::string>();
            for (const auto& entry : fs::recursive_directory_iterator(root)) {
                if (!entry.is_regular_file())
                    continue;
                std::ifstream file(entry.path(), std::ios::binary);
                const std::string bytes{std::istreambuf_iterator<char>(file),
                                        std::istreambuf_iterator<char>()};
                snapshot.source_revisions.emplace(
                    entry.path().lexically_relative(root).generic_string(),
                    authoring::exact_source_revision(bytes));
            }
            fs::create_directory(private_root);
            cli::FocusedStageOptions options{.id = request.at("recordId").as<std::string>(),
                                             .request_id = "detached-test-witness"};
            options.subject = request.at("subject").as<std::string>();
            options.locale = snapshot.locale;
            options.context = cli::FocusedPreparationContext::InteractiveEditor;
            options.inputs = noveltea::core::json_access::value_or(
                request, "testInputs", jsoncons::json(jsoncons::json::object()));
            options.space =
                noveltea::core::json_access::value_or(request, "space", std::string("canvas-2d"));
            if (request.contains("sampleTimeMs") && !request.at("sampleTimeMs").is_null())
                options.editor_sample_time_ms = request.at("sampleTimeMs").as<std::uint64_t>();
            const auto prepared = cli::prepare_focused_stage(snapshot, root, private_root, options);
            std::string diagnostics;
            for (const auto& item : prepared.diagnostics)
                diagnostics += item.message + "\n";
            require(prepared.prepared.has_value(), diagnostics);
            std::cout << noveltea::core::json_access::dump(prepared.prepared->request_wire);
            return 0;
        }
        if (argc == 6 && std::string_view(argv[1]) == "--humanoid-audition-witness") {
            Fixture fixture(fs::canonical(argv[2]));
            const auto root = fixture.directory / "project";
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto inputs = noveltea::core::json_access::parse(input).value();
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            std::set<std::string> extra_owners;
            if (inputs.contains("externalVrma"))
                extra_owners.insert("assets/" +
                                    inputs.at("externalVrma").at("assetId").as<std::string>());
            const auto admitted =
                session->prepare_focused_working(0, argv[3], argv[4], argv[5], extra_owners, true);
            require(admitted.accepted, admitted.error);
            const jsoncons::json request = jsoncons::json::object(
                {{"expectedWorkingRevision", admitted.working_revision},
                 {"requestId", "humanoid-audition"},
                 {"shaderVariant", "glsl-330"},
                 {"projectRoot", root.string()},
                 {"privateRoot", (fixture.directory / "private").string()},
                 {"snapshot",
                  jsoncons::json::object(
                      {{"accepted", true},
                       {"workingRevision", admitted.working_revision},
                       {"sourceRevision", "xxh3-128:" + std::string(32, 'a')},
                       {"graphGeneration", *admitted.graph_generation},
                       {"project",
                        noveltea::core::json_access::parse(admitted.project_json).value()},
                       {"sourceRevisions", admitted.source_revisions},
                       {"textOverlays", admitted.text_overlays},
                       {"shaderOverlays", admitted.shader_overlays},
                       {"localizedAssets", admitted.localized_assets},
                       {"owners", admitted.owners},
                       {"locale", admitted.locale}})},
                 {"request",
                  jsoncons::json::object(
                      {{"subject", argv[3]},
                       {"recordId", argv[4]},
                       {"locale", admitted.locale},
                       {"displayPreference", jsoncons::json::object({{"mode", "project"}})},
                       {"previewInputs", inputs}})}});
            const auto reply =
                cli::prepare_editor_focused_working(noveltea::core::json_access::dump(request));
            const auto after =
                session->prepare_focused_working(0, argv[3], argv[4], argv[5], extra_owners, true);
            require(after.accepted && admitted.project_json == after.project_json,
                    "Humanoid audition changed authored records.");
            std::cout << noveltea::core::json_access::dump(reply);
            return 0;
        }
        if ((argc == 6 || argc == 7) && std::string_view(argv[1]) == "--model-audition-witness") {
            Fixture fixture(fs::canonical(argv[2]));
            const auto root = fixture.directory / "project";
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            const auto snapshot =
                session->prepare_focused_working(0, argv[3], argv[4], argv[5], {}, true);
            require(snapshot.accepted, snapshot.error);
            cli::FocusedStageOptions options{.id = argv[4], .request_id = "model-audition-witness"};
            options.subject = argv[3];
            options.locale = snapshot.locale;
            options.shader_variant = argc == 7 ? "essl-300" : "glsl-330";
            options.context = cli::FocusedPreparationContext::InteractiveEditor;
            if (options.subject == "composition")
                options.space = "world-3d";
            if (options.subject == "model") {
                options.model_scene = request.at("sceneIndex").as<std::uint32_t>();
                if (request.contains("clipIndex") && !request.at("clipIndex").is_null())
                    options.model_clip = request.at("clipIndex").as<std::uint32_t>();
                options.model_source_revision = request.at("sourceRevision").as<std::string>();
                for (const auto* key : {"morphWeights", "nodeVisibility", "layers"})
                    if (request.contains(key))
                        options.model_preview_inputs[key] = request.at(key);
            } else if (options.subject == "character") {
                options.character_profile = request.at("profileId").as<std::string>();
                options.character_pose = request.at("poseId").as<std::string>();
                options.character_expression = request.at("expressionId").as<std::string>();
                if (request.contains("appearanceId"))
                    options.character_appearance = request.at("appearanceId").as<std::string>();
                if (request.contains("idleId"))
                    options.character_idle = request.at("idleId").as<std::string>();
                if (request.contains("gestureId"))
                    options.character_gesture = request.at("gestureId").as<std::string>();
                if (request.contains("sampleTimeMs") && !request.at("sampleTimeMs").is_null())
                    options.editor_sample_time_ms = request.at("sampleTimeMs").as<std::uint64_t>();
                if (request.contains("speechPreviewLevel"))
                    options.character_speech_preview =
                        request.at("speechPreviewLevel").as<double>();
            } else {
                options.model_audition = request;
            }
            const auto prepared =
                cli::prepare_focused_stage(snapshot, root, fixture.directory / "private", options);
            auto result = jsoncons::json(jsoncons::json::object(
                {{"ok", prepared.prepared.has_value()}, {"diagnostics", jsoncons::json::array()}}));
            for (const auto& item : prepared.diagnostics)
                result["diagnostics"].push_back(
                    jsoncons::json::object({{"code", item.code}, {"message", item.message}}));
            if (prepared.prepared) {
                result["document"] = prepared.prepared->request_wire;
                if (argc == 7) {
                    const auto output = fs::absolute(argv[6]);
                    require(fs::is_directory(output) && fs::is_empty(output),
                            "Model audition witness needs an empty directory.");
                    const auto& envelope = prepared.prepared->request_wire;
                    const auto fetch = output / "__focused-prepared" / std::string(32, 'a');
                    fs::create_directories(fetch);
                    for (std::size_t i = 0; i < envelope.at("resources").size(); ++i) {
                        const auto logical =
                            envelope.at("resources").at(i).at("logicalPath").as<std::string>();
                        require(logical.starts_with("project:/"), "Invalid Model witness path.");
                        fs::copy_file(prepared.prepared->resource_root / logical.substr(9),
                                      fetch / std::to_string(i));
                    }
                    std::ofstream(output / "focused-document.json")
                        << noveltea::core::json_access::dump(envelope);
                }
            }
            const auto after =
                session->prepare_focused_working(0, argv[3], argv[4], argv[5], {}, true);
            require(after.accepted && snapshot.project_json == after.project_json,
                    "Model audition must not mutate the working source.");
            std::cout << noveltea::core::json_access::dump(result);
            return 0;
        }
        if ((argc == 7 || argc == 8 || argc == 9 || argc == 10) &&
            std::string_view(argv[1]) == "--emit-interactive-witness") {
            Fixture fixture(fs::canonical(argv[2]));
            const auto root = fixture.directory / "project";
            const auto output = fs::absolute(argv[6]);
            require(fs::is_directory(output) && fs::is_empty(output),
                    "Witness output must be an empty directory.");
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            const auto snapshot =
                session->prepare_focused_working(0, argv[3], argv[4], argv[5], {}, true);
            require(snapshot.accepted, snapshot.error);
            cli::FocusedStageOptions options{.id = argv[4],
                                             .request_id = "native-interactive-witness"};
            options.subject = argv[3];
            options.locale = snapshot.locale;
            options.shader_variant = argc >= 8 ? argv[7] : "essl-300";
            options.context = cli::FocusedPreparationContext::InteractiveEditor;
            if (argc == 9) {
                require(options.subject == "material",
                        "Shape selection requires a Material witness.");
                options.material_shape = argv[8];
            }
            if (options.subject == "material")
                options.editor_sample_time_ms = 0;
            if (argc == 10) {
                require(options.subject == "model", "Scene selection requires a Model witness.");
                options.model_scene = static_cast<std::uint32_t>(std::stoul(argv[8]));
                options.model_source_revision = argv[9];
            }
            if (options.subject == "text-style") {
                options.text_playback = true;
                options.editor_sample_time_ms = 0;
                options.sample_text = "Alpha[wait]Beta[pause 500ms lock]Gamma[page]Next page";
            }
            const auto prepared =
                cli::prepare_focused_stage(snapshot, root, fixture.directory / "private", options);
            std::string diagnostics;
            for (const auto& item : prepared.diagnostics)
                diagnostics += item.message + "\n";
            require(prepared.prepared.has_value(), diagnostics);
            const auto& envelope = prepared.prepared->request_wire;
            const auto token = std::string(32, 'a');
            const auto fetch_root = output / "__focused-prepared" / token;
            fs::create_directories(fetch_root);
            for (std::size_t i = 0; i < envelope.at("resources").size(); ++i) {
                const auto logical =
                    envelope.at("resources").at(i).at("logicalPath").as<std::string>();
                require(logical.starts_with("project:/"), "Unexpected witness resource path.");
                fs::copy_file(prepared.prepared->resource_root / logical.substr(9),
                              fetch_root / std::to_string(i));
            }
            std::ofstream(output / "focused-document.json")
                << noveltea::core::json_access::dump(envelope);
            return 0;
        }
        if (argc == 5 && std::string_view(argv[1]) == "--room-document-witness") {
            Fixture fixture(fs::canonical(argv[2]));
            const auto root = fixture.directory / "project";
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            const auto snapshot =
                session->prepare_focused_working(0, "room", argv[3], argv[4], {}, true);
            require(snapshot.accepted, snapshot.error);
            cli::FocusedStageOptions options{.id = argv[3], .request_id = "room-document-witness"};
            options.subject = "room";
            options.locale = snapshot.locale;
            options.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto prepared =
                cli::prepare_focused_stage(snapshot, root, fixture.directory / "private", options);
            std::string diagnostics;
            for (const auto& item : prepared.diagnostics)
                diagnostics += item.message + "\n";
            require(prepared.prepared.has_value(), diagnostics);
            std::cout << noveltea::core::json_access::dump(prepared.prepared->request_wire);
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--room-projection-witness") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            auto project = request.at("project");
            if (noveltea::core::json_access::value_or(request, "managedLua", false))
                project = cli::lower_focused_room_managed_lua(
                    project, cli::lower_authoring_messages(project, true),
                    request.at("locale").as<std::string>());
            const auto projected =
                cli::lower_focused_room_semantics(project, request.at("roomId").as<std::string>(),
                                                  request.at("locale").as<std::string>());
            auto result = jsoncons::json(jsoncons::json::object(
                {{"room", projected.room},
                 {"world", projected.world},
                 {"ui", projected.ui},
                 {"layoutMounts", projected.layout_mounts},
                 {"animationIds", projected.animation_ids},
                 {"conditionVariableIds", projected.condition_variable_ids}}));
            if (request.contains("layoutDocuments"))
                result["layouts"] = cli::lower_focused_room_layout_mounts(
                    projected.layout_mounts, request.at("layoutDocuments"),
                    request.contains("executableRmlLayouts")
                        ? request.at("executableRmlLayouts").as<std::set<std::string>>()
                        : std::set<std::string>{});
            if (noveltea::core::json_access::value_or(request, "execution", false)) {
                const auto execution = cli::lower_focused_room_execution(
                    request.at("project"), request.at("roomId").as<std::string>(), projected,
                    [&](const std::string& path) {
                        return request.at("sources").at(path).as<std::string>();
                    });
                result["luaAdmission"] = execution.admission;
                result["queryState"] = execution.query_state;
                result["composition"] = execution.composition;
                result["executableRmlLayouts"] = execution.executable_rml_layouts;
            }
            std::cout << noveltea::core::json_access::dump(result);
            return 0;
        }
        if (argc == 5 && std::string_view(argv[1]) == "--room-semantics-witness") {
            const auto root = fs::canonical(argv[2]);
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            const auto snapshot =
                session->prepare_focused_working(0, "room", argv[3], argv[4], {}, true);
            require(snapshot.accepted, snapshot.error);
            const auto projected = cli::lower_focused_room_semantics(
                noveltea::core::json_access::parse(snapshot.project_json).value(), argv[3],
                snapshot.locale);
            std::cout << noveltea::core::json_access::dump(jsoncons::json(jsoncons::json::object(
                {{"room", projected.room},
                 {"world", projected.world},
                 {"ui", projected.ui},
                 {"layoutMounts", projected.layout_mounts},
                 {"animationIds", projected.animation_ids},
                 {"conditionVariableIds", projected.condition_variable_ids}})));
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--pseudo-witness") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto witness = noveltea::core::json_access::parse(input).value();
            jsoncons::json results = jsoncons::json::array();
            for (const auto& source : (witness.at("texts")).array_range()) {
                const auto result = authoring::pseudo_localize_text(source.as<std::string>());
                results.push_back(jsoncons::json::object(
                    {{"text", result.text}, {"boundaryOffsets", result.boundary_offsets}}));
            }
            std::cout << noveltea::core::json_access::dump(jsoncons::json(jsoncons::json::object(
                {{"texts", results},
                 {"rml",
                  authoring::pseudo_localize_rml_messages(
                      witness.at("rml").as<std::string>(),
                      witness.at("namedSources").as<std::map<std::string, std::string>>())}})));
            return 0;
        }
        if ((argc == 6 || argc == 7) && std::string_view(argv[1]) == "--emit-worker-request") {
            const auto root = fs::canonical(argv[2]);
            const auto private_root = fs::canonical(argv[3]);
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            const bool focus = argc == 7;
            const auto snapshot = session->prepare_focused_working(
                0, "stage", argv[4], "",
                focus ? std::set<std::string>{"assets/white", "materials/board-highlight"}
                      : std::set<std::string>{},
                focus);
            require(snapshot.accepted, snapshot.error);
            cli::FocusedStageOptions options{
                .id = argv[4], .request_id = "worker-witness", .width = 1280, .height = 720};
            if (std::string_view(argv[5]) != "-")
                options.camera = argv[5];
            if (focus) {
                options.context = cli::FocusedPreparationContext::InteractiveEditor;
                options.width.reset();
                options.height.reset();
                options.editor_sample_time_ms = 0;
                std::ifstream draft(argv[6]);
                require(bool(draft), "Could not read detached Focus draft.");
                draft >> options.hotspot_focus;
            }
            const auto result = cli::prepare_focused_stage(snapshot, root, private_root, options);
            std::string diagnostics;
            for (const auto& item : result.diagnostics)
                diagnostics += item.message + "\n";
            require(result.prepared.has_value(), diagnostics);
            const auto& prepared = *result.prepared;
            require(session->working_revision() == 0 &&
                        cli::verify_focused_source_revisions(snapshot, root),
                    "Worker preparation modified the admitted source.");
            const jsoncons::json request =
                jsoncons::json::object({{"schema", "noveltea.engine-render-request"},
                                        {"version", 1},
                                        {"operation", "render-frame"},
                                        {"requestId", options.request_id},
                                        {"backend", "software"},
                                        {"timeoutMs", 30'000},
                                        {"sourceRevision", prepared.source_revision},
                                        {"subject", "stage"},
                                        {"id", options.id},
                                        {"locale", prepared.locale},
                                        {"timeMs", options.time_ms},
                                        {"width", prepared.width},
                                        {"height", prepared.height},
                                        {"document", prepared.request_wire},
                                        {"resourceRoot", prepared.resource_root.string()}});
            std::ofstream output(private_root / "request.json", std::ios::binary);
            output << noveltea::core::json_access::dump(request);
            output.close();
            require(bool(output), "Could not write worker witness request.");
            return 0;
        }
        require(argc == 2 || argc == 3, "Expected spatial-reference-a and optional 3D fixture.");
        Fixture fixture(argv[1]);
        const auto root = fixture.directory / "project";
        const auto staging = fixture.directory / "private";
        {
            Fixture material_fixture(argv[1]);
            const auto material_root = material_fixture.directory / "project";
            fs::create_directories(material_root / "records/materials");
            for (const auto& [id, preset] :
                 {std::pair{"lit", "engine-3d-pbr"}, std::pair{"toon", "engine-3d-mtoon"},
                  std::pair{"flat", "engine-2d"}})
                std::ofstream(material_root / "records/materials" / (std::string(id) + ".yaml"))
                    << "id: " << id
                    << "\nlabel: Preview\ndata:\n  base:\n    kind: preset\n    preset: " << preset
                    << "\n";
            std::string material_error;
            const auto session =
                authoring::ProjectSession::open_editor(material_root, material_error);
            require(session != nullptr, material_error);
            const auto admitted = session->prepare_focused_working(0, "material", "lit");
            require(admitted.accepted, admitted.error);
            require(admitted.owners.contains("materials/lit") &&
                        !admitted.owners.contains("materials/flat"),
                    "Material preview did not pin its selected dependency closure.");
            cli::FocusedStageOptions options{.id = "lit", .request_id = "material-swatch"};
            options.subject = "material";
            for (const auto* shape : {"cube", "plane"}) {
                options.material_shape = shape;
                const auto directory = material_fixture.directory / shape;
                fs::create_directory(directory);
                const auto candidate =
                    cli::prepare_focused_stage(admitted, material_root, directory, options);
                require(candidate.prepared.has_value(),
                        candidate.diagnostics.empty() ? "Material swatch failed."
                                                      : candidate.diagnostics.front().message);
                const auto& request = candidate.prepared->request;
                require(request.kind == core::editor::FocusedEditorDocumentKind::Stage &&
                            request.material_adapter,
                        "Material swatch did not use the Stage adapter.");
                const auto& stage = candidate.prepared->request_wire.at("data").at("stages").at(0);
                require(
                    stage.at("space") == "world-3d" && stage.at("toneMapping") == "aces" &&
                        stage.at("nodes").size() == 5 &&
                        stage.at("nodes").at(1).at("mesh").at("primitive") ==
                            (std::string_view(shape) == "cube" ? "box" : "plane") &&
                        stage.at("nodes")
                                .at(1)
                                .at("mesh")
                                .at("materialApplication")
                                .at("material")
                                .at("id") == "lit" &&
                        stage.at("nodes").at(2).at("light").at("skyColor") == "#b8d0ff" &&
                        stage.at("nodes").at(3).at("light").at("intensity") == 1.8,
                    "Material swatch did not preserve its deterministic mesh and lighting rig.");
            }
            const auto toon = session->prepare_focused_working(0, "material", "toon");
            require(toon.accepted, toon.error);
            options.id = "toon";
            for (const auto* shape : {"cube", "plane"}) {
                options.material_shape = shape;
                const auto directory = material_fixture.directory / (std::string("toon-") + shape);
                fs::create_directory(directory);
                const auto candidate =
                    cli::prepare_focused_stage(toon, material_root, directory, options);
                require(candidate.prepared.has_value(),
                        candidate.diagnostics.empty() ? "MToon swatch failed."
                                                      : candidate.diagnostics.front().message);
                const auto& data = candidate.prepared->request_wire.at("data");
                require(noveltea::core::json_access::dump(data.at("shaderMaterials"))
                                    .find("engine-3d-mtoon") != std::string::npos &&
                            data.at("stages").at(0).at("nodes").at(1).at("mesh").at("primitive") ==
                                (std::string_view(shape) == "cube" ? "box" : "plane"),
                        "MToon swatch did not retain the native material and selected primitive.");
            }
            const auto flat = session->prepare_focused_working(0, "material", "flat");
            require(flat.accepted, flat.error);
            options.id = "flat";
            const auto rejected = cli::prepare_focused_stage(
                flat, material_root, material_fixture.directory / "private", options);
            require(!rejected.prepared && rejected.exit_code == 4,
                    "Non-Engine3D Material was admitted.");
            require(session->working_revision() == 0 &&
                        cli::verify_focused_source_revisions(admitted, material_root),
                    "Material swatch modified authored Project source.");
        }
        {
            Fixture text_fixture(argv[1]);
            const auto text_root = text_fixture.directory / "project";
            std::ofstream(text_root / "typography.yaml")
                << "styles:\n  sample:\n    fontFamily: sys\n    size: 96\n";
            std::ofstream(text_root / "i18n/project.yaml", std::ios::app)
                << "  fr: {supported: true, parentLocale: en, fontStack: null}\n";
            fs::create_directories(text_root / "i18n/assets");
            std::ofstream(text_root / "i18n/assets/fr.yaml")
                << "red:\n  asset: green\n  origin: ai\n  review: needs-review\n"
                   "  sourceFingerprint: fnv1a:ecfefeb37b02a0df67014ef9f7e899c3\n";
            std::string text_error;
            const auto text_session = authoring::ProjectSession::open_editor(text_root, text_error);
            require(text_session != nullptr, text_error);
            const std::string sample = "Sample [icon=red]";
            const auto admitted = text_session->prepare_focused_working(0, "text-style", "sample",
                                                                        "fr", {}, true, sample);
            require(admitted.accepted, admitted.error);
            require(admitted.owners.contains("assets/red") &&
                        admitted.owners.contains("assets/green") &&
                        !admitted.owners.contains("assets/blue") &&
                        admitted.localized_assets.at("red") == "green",
                    "Text Style sample did not pin precisely its localized icon.");
            cli::FocusedStageOptions live{.id = "sample", .request_id = "icon-sample"};
            live.subject = "text-style";
            live.locale = admitted.locale;
            live.sample_text = sample;
            live.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto candidate = cli::prepare_focused_stage(
                admitted, text_root, text_fixture.directory / "private", live);
            require(candidate.prepared.has_value(), candidate.diagnostics.empty()
                                                        ? "Icon sample preparation failed."
                                                        : candidate.diagnostics.front().message);
            const auto& prepared = *candidate.prepared;
            const auto read = [](const fs::path& path) {
                std::ifstream input(path, std::ios::binary);
                require(input.is_open(), "Missing icon bytes: " + path.string());
                return std::string(std::istreambuf_iterator<char>(input), {});
            };
            require(read(prepared.resource_root / "assets/images/red.png") ==
                        read(text_root / "assets/images/green.png"),
                    "Focused icon did not stage the selected physical image.");
            const auto invalid_dir = text_fixture.directory / "invalid";
            fs::create_directory(invalid_dir);
            live.sample_text = "[icon=blue]";
            require(!cli::prepare_focused_stage(admitted, text_root, invalid_dir, live).prepared,
                    "Detached sample escaped its pinned icon authority.");
            require(text_session->working_revision() == 0 &&
                        cli::verify_focused_source_revisions(admitted, text_root),
                    "Text Style icon preparation mutated the working or disk source.");
        }
        // A real admitted standalone Stage, with a mask not referenced by its
        // persisted Visual. Focus may add that root without touching the source.
        {
            Fixture focus_fixture(argv[1]);
            const auto focus_root = focus_fixture.directory / "project";
            const auto file = focus_root / "records/stages/layered.yaml";
            std::ofstream(file, std::ios::trunc)
                << "id: layered\nlabel: Focus witness\ndata:\n  space: canvas-2d\n"
                   "  nodes:\n    - id: camera\n      camera: {projection: canvas-2d, "
                   "referenceSize: [1920, 1080]}\n"
                   "    - id: visual\n      bounds: {x: 0, \"y\": 0, width: 200, height: 200}\n"
                   "      visual: {kind: image, image: red}\n";
            fs::copy_file(fs::path(argv[1]).parent_path() /
                              "feature-lab/shaders/board-highlight.fs.sc",
                          focus_root / "shaders/board-highlight.fs.sc");
            fs::copy_file(fs::path(argv[1]).parent_path() /
                              "feature-lab/records/materials/board-highlight.yaml",
                          focus_root / "records/materials/board-highlight.yaml");
            std::string focus_error;
            const auto focus_session =
                authoring::ProjectSession::open_editor(focus_root, focus_error);
            require(focus_session != nullptr, focus_error);
            const auto admitted = focus_session->prepare_focused_working(
                0, "stage", "layered", "", {"assets/white", "materials/board-highlight"}, true);
            require(admitted.accepted && admitted.owners.contains("assets/white") &&
                        admitted.owners.contains("materials/board-highlight"),
                    admitted.error);
            cli::FocusedStageOptions live{.id = "layered", .request_id = "focus-witness"};
            live.context = cli::FocusedPreparationContext::InteractiveEditor;
            live.hotspot_focus = jsoncons::json::object(
                {{"nodePath", jsoncons::json::array({"visual"})},
                 {"storage", "named"},
                 {"regions",
                  jsoncons::json::array({jsoncons::json::object(
                      {{"id", "triangle"},
                       {"shape", "polygon"},
                       {"polygon", jsoncons::json::array({jsoncons::json::array({0, 0}),
                                                          jsoncons::json::array({1, 0}),
                                                          jsoncons::json::array({0, 1})})},
                       {"hitTolerance", 6},
                       {"alphaMask", jsoncons::json::object(
                                         {{"$ref", jsoncons::json::object({{"collection", "assets"},
                                                                           {"id", "white"}})}})},
                       {"maskMode", "indexed"},
                       {"maskIndex", 240},
                       {"highlight",
                        jsoncons::json::object(
                            {{"kind", "material"},
                             {"materialApplication",
                              jsoncons::json::object(
                                  {{"material", jsoncons::json::object(
                                                    {{"$ref", jsoncons::json::object(
                                                                  {{"collection", "materials"},
                                                                   {"id", "board-highlight"}})}})},
                                   {"parameters", jsoncons::json::object()},
                                   {"textures", jsoncons::json::object()}})}})}})})},
                 {"selectedRegion", "triangle"}});
            const auto focused = cli::prepare_focused_stage(
                admitted, focus_root, focus_fixture.directory / "private", live);
            require(focused.prepared.has_value(), focused.diagnostics.empty()
                                                      ? "Focus draft did not prepare."
                                                      : focused.diagnostics.front().message);
            const auto& wire = focused.prepared->request_wire.at("data");
            require(wire.at("hotspotFocus").at("regionId") == "triangle" &&
                        wire.at("stages")
                                .at(0)
                                .at("nodes")
                                .at(1)
                                .at("inputRegions")
                                .at(0)
                                .at("maskIndex") == 240 &&
                        wire.at("stages")
                                .at(0)
                                .at("nodes")
                                .at(1)
                                .at("inputRegions")
                                .at(0)
                                .at("highlight")
                                .at("kind") == "material",
                    "Draft geometry or selected highlight was lost during lowering.");
            require(focus_session->working_revision() == 0 &&
                        cli::verify_focused_source_revisions(admitted, focus_root),
                    "Focus preparation mutated admitted working or disk source.");
            const auto invalid_dir = focus_fixture.directory / "invalid";
            fs::create_directory(invalid_dir);
            live.hotspot_focus["nodePath"] = jsoncons::json::array({"camera"});
            require(!cli::prepare_focused_stage(admitted, focus_root, invalid_dir, live).prepared,
                    "Focus accepted a non-Visual origin.");
        }
        std::ofstream(root / "records/stages/layered-pan.yaml", std::ios::trunc) << "broken: [\n";
        std::string error;
        const auto session = authoring::ProjectSession::open_editor(root, error);
        require(session != nullptr, error);
        const auto snapshot = session->prepare_focused_working(0, "stage", "layered");
        require(snapshot.accepted, snapshot.error);
        // A qualified identity must never fall back to the standalone Stage
        // of the same local ID when the Room does not own that Stage.
        const auto inline_snapshot =
            session->prepare_focused_working(0, "stage", "room:hall:layered");
        require(!inline_snapshot.accepted,
                "Current-format source admitted an unowned inline Stage identity.");
        {
            Fixture inline_fixture(argv[1]);
            const auto inline_root = inline_fixture.directory / "project";
            std::ofstream(inline_root / "records/rooms/hall.yaml", std::ios::trunc) << R"(id: hall
label: Room hall
archetype: null
archetypeOverrides: {}
traits: []
localProperties: []
data:
  displayName: Room hall
  stages:
    - inline:
        id: foreground
        space: canvas-2d
        nodes:
          - id: camera
            camera: {projection: canvas-2d, referenceSize: [1920, 1080]}
)";
            const auto inline_session = authoring::ProjectSession::open_editor(inline_root, error);
            require(inline_session != nullptr, error);
            const auto admitted =
                inline_session->prepare_focused_working(0, "stage", "room:hall:foreground");
            require(admitted.accepted && admitted.owners.contains("rooms/hall") &&
                        !admitted.owners.contains("stages/foreground") &&
                        admitted.inline_stage_origin.has_value(),
                    admitted.error);
            cli::FocusedStageOptions inline_options{.id = "room:hall:foreground",
                                                    .request_id = "inline-source"};
            const auto candidate = cli::prepare_focused_stage(
                admitted, inline_root, inline_fixture.directory / "private", inline_options);
            require(candidate.prepared.has_value(),
                    candidate.diagnostics.empty() ? "Room-owned Stage source failed preparation."
                                                  : candidate.diagnostics.front().message);
            const auto decoded = core::editor::decode_editor_stage_preview_document_text(
                candidate.prepared->request.data_json);
            require(decoded && decoded.value().mounts.size() == 1 &&
                        decoded.value().mounts.front().stage.text() == inline_options.id &&
                        cli::verify_focused_source_revisions(admitted, inline_root),
                    "Room-owned Stage source lost its identity or source proof.");
        }
        cli::FocusedStageOptions options{
            .id = "layered", .request_id = "fixture", .width = 640, .height = 480};
        auto result = cli::prepare_focused_stage(snapshot, root, staging, options);
        std::string diagnostics;
        for (const auto& item : result.diagnostics)
            diagnostics += item.message + "\n";
        require(result.exit_code == 0 && result.prepared.has_value(), diagnostics);
        const auto& prepared = *result.prepared;
        require(prepared.width == 640 && prepared.height == 360 &&
                    prepared.source_revision.starts_with("sha256:") &&
                    prepared.request.record_id == "layered" && !prepared.request.room_adapter,
                "Focused Stage dimensions or request identity mismatch.");
        require(prepared.request.resources.size() >= 6,
                "Missing pinned assets or custom Shader outputs.");
        for (const auto& entry : prepared.request.resources) {
            const auto path = prepared.resource_root / entry.logical_path.substr(9);
            std::ifstream input(path, std::ios::binary);
            const std::string bytes{std::istreambuf_iterator<char>(input),
                                    std::istreambuf_iterator<char>()};
            const auto hash =
                "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
            require(input.is_open() && bytes.size() == entry.byte_size &&
                        hash == entry.content_hash,
                    "Staged resource digest mismatch: " + entry.logical_path);
        }
        require(!fs::exists(staging / "sources") &&
                    !fs::exists(prepared.resource_root / "records") &&
                    cli::verify_focused_source_revisions(snapshot, root),
                "Focused preparation retained scratch sources or lost source proof.");
        const auto repeated_dir = fixture.directory / "repeated";
        fs::create_directory(repeated_dir);
        const auto repeated = cli::prepare_focused_stage(snapshot, root, repeated_dir, options);
        require(repeated.prepared && repeated.prepared->request_wire == prepared.request_wire,
                "Repeated fixed-input preparation produced a different document or manifest.");
        {
            // Exercise the private normalized projection which #735 will
            // supply from a Room-owned source. No V1 source record is migrated.
            auto detached = snapshot;
            detached.owners.erase("stages/layered");
            detached.owners.insert("rooms/hall");
            const std::string room_path = "records/rooms/hall.yaml";
            std::ifstream room_source(root / room_path, std::ios::binary);
            require(room_source.is_open(), "Missing fixture Room source.");
            const std::string room_bytes{std::istreambuf_iterator<char>(room_source),
                                         std::istreambuf_iterator<char>()};
            detached.source_revisions[room_path] = authoring::exact_source_revision(room_bytes);
            detached.inline_stage_origin =
                authoring::ProjectSession::FocusedWorkingPreparation::InlineStageOrigin{"hall",
                                                                                        "layered"};
            const auto inline_dir = fixture.directory / "inline-stage";
            fs::create_directory(inline_dir);
            auto inline_options = options;
            inline_options.id = "room:hall:layered";
            inline_options.camera = "/camera";
            const auto candidate =
                cli::prepare_focused_stage(detached, root, inline_dir, inline_options);
            require(candidate.prepared.has_value(), candidate.diagnostics.empty()
                                                        ? "Inline Stage preparation failed."
                                                        : candidate.diagnostics.front().message);
            require(candidate.prepared->request.record_id == inline_options.id &&
                        candidate.prepared->source_revision != prepared.source_revision &&
                        candidate.prepared->request_wire.at("data").at("inlineStageRoom") == "hall",
                    "Inline Stage lost its private owner or source identity.");
            auto decoded = core::editor::decode_editor_stage_preview_document_text(
                candidate.prepared->request.data_json);
            require(decoded && decoded.value().mounts.size() == 1 &&
                        decoded.value().mounts.front().stage.text() == inline_options.id,
                    "Inline Stage did not survive focused preparation and decoding.");
            const auto wrong_dir = fixture.directory / "wrong-inline-stage";
            fs::create_directory(wrong_dir);
            inline_options.id = "room:lobby:layered";
            require(
                !cli::prepare_focused_stage(detached, root, wrong_dir, inline_options).prepared &&
                    fs::is_empty(wrong_dir),
                "Wrong inline Stage owner was admitted or leaked private resources.");
        }
        {
            require(!prepared.request_wire.at("data").contains("typography"),
                    "Absent Typography should use engine defaults.");
            Fixture styled_fixture(argv[1]);
            const auto styled_root = styled_fixture.directory / "project";
            const auto styled_session = authoring::ProjectSession::open_editor(styled_root, error);
            require(styled_session != nullptr, error);
            const auto edit = styled_session->patch(
                styled_session->working_revision(),
                {{authoring::RoomPatch::Operation::Add, "/typography",
                  R"({"defaultStyle":"body","styles":{"body":{"fontFamily":"sys","size":28,"letterSpacing":2}}})"}});
            require(edit.accepted && edit.snapshot.valid, "Working Typography was rejected.");
            const auto styled_snapshot = styled_session->prepare_focused_working(
                styled_session->working_revision(), "stage", "layered");
            require(styled_snapshot.accepted, styled_snapshot.error);
            require(styled_snapshot.owners.contains("typography"),
                    "Focused preparation omitted the Typography owner.");
            const auto styled_dir = styled_fixture.directory / "private";
            const auto styled =
                cli::prepare_focused_stage(styled_snapshot, styled_root, styled_dir, options);
            require(styled.prepared.has_value(), styled.diagnostics.empty()
                                                     ? "Styled focused Stage failed."
                                                     : styled.diagnostics.front().message);
            const auto& typography = styled.prepared->request_wire.at("data").at("typography");
            require(typography.at("defaultStyle") == "body" &&
                        typography.at("styles").at("body").at("size") == 28,
                    "Focused preview did not carry the effective working Typography.");
            const auto settings_scopes = styled_session->resolve_save_units({"project:settings"});
            require(!settings_scopes.contains("typography"),
                    "Project Settings Save claimed Typography.");
            const auto typography_scopes =
                styled_session->resolve_save_units({"project:typography"});
            require(typography_scopes.size() == 1 && typography_scopes.contains("typography"),
                    "Typography did not resolve its own physical Save unit.");
            const auto saved = styled_session->save_owners(
                styled_session->working_revision(), {"typography"}, false,
                authoring::TransactionDecision::KeepComments, typography_scopes);
            require(saved.accepted && fs::exists(styled_root / "typography.yaml"),
                    "Native Typography Save failed: " + saved.error);
            const auto local =
                styled_session->patch(styled_session->working_revision(),
                                      {{authoring::RoomPatch::Operation::Replace,
                                        "/typography/styles/body/letterSpacing", "3"}});
            require(local.accepted, local.error);
            std::ofstream(styled_root / "typography.yaml")
                << "defaultStyle: body\nstyles:\n  body:\n    fontFamily: sys\n"
                   "    size: 36\n    letterSpacing: 2\n";
            const auto reconciled = styled_session->reconcile_owner("typography");
            require(reconciled.accepted, reconciled.error);
            const auto owner = styled_session->record_snapshot("typography");
            require(owner && owner->valid && owner->dirty && owner->conflicting_paths.empty(),
                    "Disjoint external Typography edit did not reconcile.");
            const auto merged = noveltea::core::json_access::parse(owner->source_json).value();
            require(merged.at("styles").at("body").at("size") == 36 &&
                        merged.at("styles").at("body").at("letterSpacing") == 3,
                    "Typography reconciliation lost a working or external edit.");
            const auto removed = styled_session->patch(
                styled_session->working_revision(),
                {{authoring::RoomPatch::Operation::Remove, "/typography", ""}});
            require(removed.accepted && removed.snapshot.valid,
                    "Working Typography deletion was rejected.");
        }
        {
            Fixture controller_fixture(argv[1]);
            const auto controller_root = controller_fixture.directory / "project";
            fs::create_directories(controller_root / "records/variables");
            std::ofstream(controller_root / "records/variables/preview-count.yaml")
                << "id: preview-count\nlabel: Preview Count\ndata:\n  type: integer\n  value: 7\n";
            const auto controller_session =
                authoring::ProjectSession::open_editor(controller_root, error);
            require(controller_session != nullptr, error);
            const auto edit = controller_session->patch(
                controller_session->working_revision(),
                {{authoring::RoomPatch::Operation::Add, "/stages/layered/data/nodes/0/controller",
                  R"({"script":{"$ref":{"collection":"scripts","id":"bootstrap"}},"fixedStepMs":10})"},
                 {authoring::RoomPatch::Operation::Replace, "/rooms/hall-pan/localProperties",
                  R"([{"id":"locked","type":"boolean","nullable":false,"value":true}])"}});
            require(edit.accepted && edit.snapshot.valid,
                    "Working Stage Controller attachment was rejected: " + edit.error);
            const auto admitted = controller_session->prepare_focused_working(
                controller_session->working_revision(), "stage", "layered", "", {}, true);
            require(admitted.accepted, admitted.error);
            cli::FocusedStageOptions live{.id = "layered", .request_id = "controller-live"};
            live.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto candidate = cli::prepare_focused_stage(
                admitted, controller_root, controller_fixture.directory / "private", live);
            require(candidate.prepared.has_value(), candidate.diagnostics.empty()
                                                        ? "Controller preview preparation failed."
                                                        : candidate.diagnostics.front().message);
            const auto& data = candidate.prepared->request_wire.at("data");
            require(data.contains("controllerResources") && data.contains("localization"),
                    "Interactive Controller preview omitted its execution catalog.");
            auto decoded = core::editor::decode_editor_stage_preview_document_text(
                noveltea::core::json_access::dump(data));
            require(decoded && decoded.value().controllers &&
                        decoded.value().controllers->catalog.graph.has_value(),
                    "Controller catalog did not decode into a validated dependency graph.");
            const auto& catalog = decoded.value().controllers->catalog;
            const auto& queries = decoded.value().controllers->queries;
            require(std::ranges::any_of(queries.variables,
                                        [](const auto& value) {
                                            return value.id == "preview-count" &&
                                                   value.value == core::editor::TypedFocusedScalar{
                                                                      std::int64_t{7}};
                                        }),
                    "Detached Controller cannot query unreferenced Global Properties.");
            require(std::ranges::any_of(queries.properties,
                                        [](const auto& value) {
                                            return value.identity.owner_kind == "room" &&
                                                   value.identity.owner_id == "hall-pan" &&
                                                   value.identity.property_id == "locked" &&
                                                   !value.missing &&
                                                   value.value ==
                                                       core::editor::TypedFocusedScalar{true};
                                        }),
                    "Detached Controller omitted an unsaved Room Property.");
            require(!admitted.owners.contains("rooms/hall-pan") &&
                        !admitted.owners.contains("stages/layered-pan") &&
                        admitted.source_revisions.contains("records/rooms/hall-pan.yaml") &&
                        admitted.source_revisions.contains("records/variables/preview-count.yaml"),
                    "Controller query state did not retain its independent source fence.");
            const auto script = std::ranges::find_if(catalog.scripts, [](const auto& script) {
                return script.id.text() == "bootstrap";
            });
            require(script != catalog.scripts.end(), "Controller Script Module was not retained.");
            require(std::ranges::any_of(candidate.prepared->request.resources,
                                        [](const auto& resource) {
                                            return resource.logical_path ==
                                                       "project:/scripts/bootstrap.lua" &&
                                                   resource.kind == "lua";
                                        }),
                    "Controller Script source was not pinned.");
            auto malformed = data;
            malformed["controllerResources"]["scripts"] = jsoncons::json::array();
            require(!core::editor::decode_editor_stage_preview_document_text(
                        noveltea::core::json_access::dump(malformed)),
                    "Controller preview admitted a missing Script Module.");
            malformed = data;
            malformed["controllerResources"]["variables"].push_back(jsoncons::json::object(
                {{"id", "invalid"}, {"type", "unknown"}, {"value", nullptr}}));
            require(!core::editor::decode_editor_stage_preview_document_text(
                        noveltea::core::json_access::dump(malformed)),
                    "Controller preview admitted an unknown Global Property type.");
            malformed = data;
            malformed["controllerResources"]["properties"].push_back(
                (malformed["controllerResources"]["properties"]).at(0));
            require(!core::editor::decode_editor_stage_preview_document_text(
                        noveltea::core::json_access::dump(malformed)),
                    "Controller preview admitted a duplicate Property identity.");
            malformed = data;
            malformed["controllerResources"]["characterLocations"].push_back(jsoncons::json::object(
                {{"characterId", "guide"},
                 {"location", jsoncons::json::object({{"kind", "unknown"}})}}));
            require(!core::editor::decode_editor_stage_preview_document_text(
                        noveltea::core::json_access::dump(malformed)),
                    "Controller preview admitted a malformed Character location.");
            malformed = data;
            malformed["controllerResources"]["bootstrap"] = "bootstrap";
            require(!core::editor::decode_editor_stage_preview_document_text(
                        noveltea::core::json_access::dump(malformed)),
                    "Controller preview admitted bootstrap execution authority.");
            const auto static_dir = controller_fixture.directory / "static";
            fs::create_directory(static_dir);
            const auto neutral =
                cli::prepare_focused_stage(admitted, controller_root, static_dir, options);
            require(neutral.prepared &&
                        !neutral.prepared->request_wire.at("data").contains("controllerResources"),
                    "Static rendering received live Controller execution authority.");
            const auto room_admission = controller_session->prepare_focused_working(
                controller_session->working_revision(), "room", "hall", "", {}, true);
            require(room_admission.accepted, room_admission.error);
            cli::FocusedStageOptions room_live{.id = "hall", .request_id = "room-controller-live"};
            room_live.subject = "room";
            room_live.locale = room_admission.locale;
            room_live.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto room_live_dir = controller_fixture.directory / "room-live";
            fs::create_directory(room_live_dir);
            const auto room_candidate = cli::prepare_focused_stage(room_admission, controller_root,
                                                                   room_live_dir, room_live);
            require(room_candidate.prepared.has_value(),
                    room_candidate.diagnostics.empty()
                        ? "Room Controller preview preparation failed."
                        : room_candidate.diagnostics.front().message);
            const auto& room_data = room_candidate.prepared->request_wire.at("data");
            require(room_data.at("spatial").contains("controllerResources"),
                    "Interactive Room omitted its mounted Controller execution catalog.");
            auto decoded_room = core::editor::decode_editor_room_preview_document_text(
                noveltea::core::json_access::dump(room_data));
            require(decoded_room && decoded_room.value().spatial &&
                        decoded_room.value().spatial->controllers &&
                        decoded_room.value().spatial->controllers->catalog.graph.has_value(),
                    "Room Controller resources failed native preview decoding.");
            require(std::ranges::any_of(
                        decoded_room.value().spatial->controllers->queries.variables,
                        [](const auto& value) {
                            return value.id == "preview-count" &&
                                   value.value == core::editor::TypedFocusedScalar{std::int64_t{7}};
                        }),
                    "Mounted Room Controller omitted its independent Global query evidence.");
            const auto saved = controller_session->save_owners(
                controller_session->working_revision(), {"stages/layered", "rooms/hall-pan"}, false,
                authoring::TransactionDecision::KeepComments);
            require(saved.accepted, "Native Controller Save failed: " + saved.error);
            const auto reopened = authoring::ProjectSession::open_editor(controller_root, error);
            require(reopened != nullptr, error);
            const auto inspected = reopened->inspect_record("stages/layered");
            require(inspected.accepted, inspected.error);
            const auto reopened_stage = reopened->record_snapshot("stages/layered");
            require(reopened_stage && reopened_stage->valid && !reopened_stage->dirty,
                    "Saved Controller Stage could not be reopened cleanly.");
            const auto reopened_admission = reopened->prepare_focused_working(
                reopened->working_revision(), "stage", "layered", "", {}, true);
            require(reopened_admission.accepted, reopened_admission.error);
            const auto reopened_dir = controller_fixture.directory / "reopened";
            fs::create_directory(reopened_dir);
            const auto reopened_candidate =
                cli::prepare_focused_stage(reopened_admission, controller_root, reopened_dir, live);
            require(reopened_candidate.prepared.has_value(),
                    "Saved Controller Stage did not prepare after reopening.");
            require(reopened_candidate.prepared->request_wire.at("data").at(
                        "controllerResources") == data.at("controllerResources"),
                    "Saved and working Controller query/resource projections diverged.");
        }
        {
            Fixture authoring_fixture(argv[1]);
            const auto authoring_root = authoring_fixture.directory / "project";
            fs::create_directories(authoring_root / "records/scenes");
            fs::create_directories(authoring_root / "records/tests");
            fs::create_directories(authoring_root / "records/variables");
            std::ofstream(authoring_root / "records/variables/preview-count.yaml")
                << "id: preview-count\nlabel: Preview Count\ndata:\n  type: integer\n  value: 7\n";
            std::ofstream(authoring_root / "records/stages/activity.yaml") << R"(id: activity
label: Activity
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d, referenceSize: [1920, 1080]}
)";
            std::ofstream(authoring_root / "records/scenes/activity.yaml") << R"(id: activity
label: Activity Scene
data:
  displayName: Activity Scene
  stage: {kind: inherited}
  events:
    - id: after
      label: Continue
      type: wait
      timeline: {trackId: main, startMs: 0, durationMs: 0}
      waitKind: input
      skippable: false
  terminal: {kind: complete-game}
)";
            std::ofstream(authoring_root / "records/tests/activity.yaml") << R"(id: activity
label: Activity Test
data:
  displayName: Activity Test
  steps:
    - {id: start, label: Start, input: tick}
)";
            auto authoring = authoring::ProjectSession::open_editor(authoring_root, error);
            require(authoring != nullptr, error);
            const auto
                edit =
                    authoring
                        ->patch(authoring->working_revision(),
                                {{authoring::RoomPatch::Operation::Add,
                                  "/stages/activity/data/nodes/0/controller",
                                  R"({"script":{"$ref":{"collection":"scripts","id":"bootstrap"}},"activityContract":{"inputs":{"count":{"type":"integer"}},"outcomes":{"done":{"payload":{"type":"integer"}}},"allowCancel":true},"escapeBehavior":"cancel-activity"})"},
                                 {authoring::RoomPatch::Operation::Add, "/sessionStages",
                                  R"([{"slotId":"overlay","stage":{"$ref":{"collection":"stages","id":"layered-pan"}},"order":2,"visible":true,"admitsInput":false,"duringModalActivity":"hide"}])"},
                                 {authoring::RoomPatch::Operation::Add, "/rooms/hall/data/features",
                                  R"([{"id":"panel","label":"Panel","traits":[],"localProperties":[],"defaultProperties":[],"inventories":[]}])"},
                                 {authoring::RoomPatch::Operation::Replace, "/scenes/activity/data/events", R"([{"id":"mount","label":"Mount","type":"mount-stage","timeline":{"trackId":"main","startMs":0,"durationMs":0},"owner":"invocation","slotId":"overlay","stage":{"$ref":{"collection":"stages","id":"layered-pan"}},"order":1,"bounds":{"x":0.1,"y":0.1,"width":0.8,"height":0.8},"visible":true,"admitsInput":false,"duringModalActivity":"visible"},{"id":"activity","label":"Play","type":"run-stage-activity","timeline":{"trackId":"main","startMs":0,"durationMs":0},"inputs":{"count":{"globalProperty":{"$ref":{"collection":"variables","id":"preview-count"}}}},"stage":{"$ref":{"collection":"stages","id":"activity"}},"outcomes":{"done":{"targetStepId":"unmount","payloadProperty":{"$ref":{"collection":"variables","id":"preview-count"}}}},"onCancel":"after","onFault":"after","bounds":{"x":0,"y":0,"width":1,"height":1}},{"id":"unmount","label":"Unmount","type":"unmount-stage","timeline":{"trackId":"main","startMs":0,"durationMs":0},"owner":"invocation","slotId":"overlay"},{"id":"after","label":"Continue","type":"wait","timeline":{"trackId":"main","startMs":0,"durationMs":0},"waitKind":"input","skippable":false}])"},
                                 {authoring::RoomPatch::Operation::Replace,
                                  "/tests/activity/data/steps",
                                  R"([{"id":"start","label":"Start","input":"stage-activity-outcome","stageActivityOutcome":{"outcome":"done","payload":8,"expectInputs":{"count":7}},"expectations":[{"id":"exit","type":"spatial-clickable","operator":"present","spatialClickable":{"targetKind":"exit","targetId":"pan","roomId":"hall","allowInconclusive":true}}]},{"id":"activate","label":"Activate panel","input":"primary-activate","verifyClickable":true,"subjectAction":{"subject":{"kind":"feature","feature":{"ownerKind":"room","room":{"$ref":{"collection":"rooms","id":"hall"}},"featureId":"panel"}}}}])"}});
            require(edit.accepted, "Native Activity authoring edit failed: " + edit.error);
            const std::vector<std::string> owners{"project", "stages/activity", "scenes/activity",
                                                  "tests/activity", "rooms/hall"};
            std::map<std::string, jsoncons::json> working;
            for (const auto& owner : owners) {
                const auto state = owner == "project" ? std::optional{authoring->snapshot()}
                                                      : authoring->record_snapshot(owner);
                require(state && state->valid,
                        "Invalid working Activity authoring owner: " + owner);
                working.emplace(owner,
                                noveltea::core::json_access::parse(state->normalized_json).value());
            }
            const auto working_validation = authoring->validate_working_project();
            const auto relevant_diagnostics = [](const auto& validation) {
                std::set<std::tuple<std::string, std::string, std::string>> result;
                for (const auto& issue : validation.diagnostics) {
                    require(!issue.code.starts_with("test.spatial."),
                            "Test-run spatial warning leaked into Project validation.");
                    result.emplace(issue.path, issue.code, issue.severity);
                }
                return result;
            };
            const auto saved = authoring->save_owners(authoring->working_revision(), owners, false,
                                                      authoring::TransactionDecision::KeepComments);
            require(saved.accepted, "Native Activity authoring Save failed: " + saved.error);
            authoring.reset();
            const auto reopened = authoring::ProjectSession::open_editor(authoring_root, error);
            require(reopened != nullptr, error);
            const auto cold_validation =
                authoring::ProjectSession::validate_cold_project(authoring_root, error);
            require(cold_validation && cold_validation->valid == working_validation.valid &&
                        relevant_diagnostics(*cold_validation) ==
                            relevant_diagnostics(working_validation),
                    "Saved and working Activity authoring validation diverged.");
            for (const auto& owner : owners) {
                if (owner != "project")
                    require(reopened->inspect_record(owner).accepted, "Cannot reopen " + owner);
                const auto state = owner == "project" ? std::optional{reopened->snapshot()}
                                                      : reopened->record_snapshot(owner);
                require(state && state->valid && !state->dirty &&
                            noveltea::core::json_access::parse(state->normalized_json).value() ==
                                working.at(owner),
                        "Native Activity authoring round trip changed " + owner);
            }
        }
        {
            const auto interactive_dir = fixture.directory / "interactive";
            fs::create_directory(interactive_dir);
            cli::FocusedStageOptions live{.id = "layered", .request_id = "live"};
            live.context = cli::FocusedPreparationContext::InteractiveEditor;
            live.editor_display = cli::FocusedEditorDisplayPreference{4, 3, true};
            const auto admitted =
                session->prepare_focused_working(0, "stage", "layered", "", {}, true);
            require(admitted.accepted, admitted.error);
            const auto candidate =
                cli::prepare_focused_stage(admitted, root, interactive_dir, live);
            require(candidate.prepared.has_value(), candidate.diagnostics.empty()
                                                        ? "Interactive Stage failed."
                                                        : candidate.diagnostics.front().message);
            const auto& data = candidate.prepared->request_wire.at("data");
            const auto& profile = data.at("environment").at("profile");
            require(data.at("sampleTimeMs").is_null() && !data.contains("localization") &&
                        !data.contains("typography") &&
                        profile.at("name") == "custom-4x3-portrait" &&
                        candidate.prepared->width == candidate.prepared->height * 3 / 4,
                    "Interactive Stage retained static execution or lost the editor profile.");
            const auto scrub_dir = fixture.directory / "scrub";
            fs::create_directory(scrub_dir);
            live.editor_sample_time_ms = 750;
            const auto scrub = cli::prepare_focused_stage(admitted, root, scrub_dir, live);
            require(scrub.prepared &&
                        scrub.prepared->request_wire.at("data").at("sampleTimeMs") == 750 &&
                        scrub.prepared->request_wire.at("resourceRevision") ==
                            candidate.prepared->request_wire.at("resourceRevision"),
                    "Interactive scrubbing changed physical resource identity.");
            const auto private_dir = fixture.directory / "host-operation";
            fs::create_directory(private_dir);
            const std::string proof = "xxh3-128:" + std::string(32, 'a');
            jsoncons::json request = jsoncons::json::object(
                {{"expectedWorkingRevision", admitted.working_revision},
                 {"requestId", "detached-host"},
                 {"shaderVariant", "glsl-330"},
                 {"projectRoot", root.string()},
                 {"privateRoot", private_dir.string()},
                 {"snapshot",
                  jsoncons::json::object(
                      {{"accepted", true},
                       {"workingRevision", admitted.working_revision},
                       {"sourceRevision", proof},
                       {"graphGeneration", *admitted.graph_generation},
                       {"project",
                        noveltea::core::json_access::parse(admitted.project_json).value()},
                       {"sourceRevisions", admitted.source_revisions},
                       {"textOverlays", admitted.text_overlays},
                       {"shaderOverlays", admitted.shader_overlays},
                       {"localizedAssets", admitted.localized_assets},
                       {"owners", admitted.owners},
                       {"locale", admitted.locale}})},
                 {"request",
                  jsoncons::json::object(
                      {{"subject", "stage"},
                       {"recordId", "layered"},
                       {"locale", admitted.locale},
                       {"displayPreference", jsoncons::json::object({{"mode", "project"}})},
                       {"previewInputs", jsoncons::json::object({{"sampleTimeMs", nullptr}})}})}});
            request["expectedWorkingRevision"] = admitted.working_revision + 1;
            const auto wrong =
                cli::prepare_editor_focused_working(noveltea::core::json_access::dump(request));
            require(wrong.at("ok") == false && fs::is_empty(private_dir),
                    "Host operation accepted a mismatched working revision.");
            request["expectedWorkingRevision"] = admitted.working_revision;
            const auto reply =
                cli::prepare_editor_focused_working(noveltea::core::json_access::dump(request));
            require(reply.at("ok") == true,
                    "Detached host operation failed: " + noveltea::core::json_access::dump(reply));
            require(reply.at("admissionSourceRevision") == proof &&
                        reply.at("document").at("requestId") == "detached-host" &&
                        reply.at("document").at("data").at("sampleTimeMs").is_null(),
                    "Host operation lost the detached admission identity.");
        }
        const auto selected_dir = fixture.directory / "selected";
        fs::create_directory(selected_dir);
        options.camera = "camera";
        const auto selected = cli::prepare_focused_stage(snapshot, root, selected_dir, options);
        require(selected.prepared && selected.prepared->request_wire.at("data")
                                             .at("stages")
                                             .at(0)
                                             .at("outputs")
                                             .size() == 1,
                "Canonical default camera selection failed.");
        const auto invalid_dir = fixture.directory / "invalid";
        fs::create_directory(invalid_dir);
        options.camera = "missing-camera";
        const auto invalid = cli::prepare_focused_stage(snapshot, root, invalid_dir, options);
        require(invalid.exit_code == 4 && !invalid.prepared && fs::is_empty(invalid_dir),
                "Invalid camera did not fail closed.");
        options.camera.reset();
        {
            Fixture explicit_camera(argv[1]);
            const auto explicit_root = explicit_camera.directory / "project";
            const auto stage_file = explicit_root / "records/stages/layered.yaml";
            std::ofstream(stage_file, std::ios::app)
                << "\n  outputs:\n"
                   "    - camera: {compositionInstances: [], terminal: [camera]}\n"
                   "      target: {kind: viewport, bounds: {x: 0.25, \"y\": 0.25, width: 0.5, "
                   "height: 0.5}}\n";
            auto explicit_session = authoring::ProjectSession::open_editor(explicit_root, error);
            require(explicit_session != nullptr, error);
            auto explicit_snapshot =
                explicit_session->prepare_focused_working(0, "stage", "layered");
            require(explicit_snapshot.accepted, explicit_snapshot.error);
            options.camera = "/camera";
            const auto explicit_result = cli::prepare_focused_stage(
                explicit_snapshot, explicit_root, explicit_camera.directory / "private", options);
            require(explicit_result.prepared.has_value(), "Explicit viewport preparation failed.");
            const auto& output = explicit_result.prepared->request_wire.at("data")
                                     .at("stages")
                                     .at(0)
                                     .at("outputs")
                                     .at(0)
                                     .at("target");
            require(output.at("bounds").at("x") == 0.25 && output.at("bounds").at("width") == 0.5,
                    "Camera selection changed the authored viewport.");
            std::ofstream(stage_file, std::ios::app)
                << "    - camera: {compositionInstances: [], terminal: [camera]}\n"
                   "      target: {kind: viewport}\n";
            explicit_session = authoring::ProjectSession::open_editor(explicit_root, error);
            require(explicit_session != nullptr, error);
            explicit_snapshot = explicit_session->prepare_focused_working(0, "stage", "layered");
            require(explicit_snapshot.accepted, explicit_snapshot.error);
            const auto ambiguous_dir = explicit_camera.directory / "ambiguous";
            fs::create_directory(ambiguous_dir);
            const auto ambiguous = cli::prepare_focused_stage(explicit_snapshot, explicit_root,
                                                              ambiguous_dir, options);
            require(ambiguous.exit_code == 4 && !ambiguous.prepared && fs::is_empty(ambiguous_dir),
                    "Ambiguous Camera output was accepted.");
            options.camera.reset();
        }
        const auto image = root / "assets/images/red.png";
        std::ofstream(image, std::ios::binary | std::ios::app) << "drift";
        require(!cli::verify_focused_source_revisions(snapshot, root),
                "Changed Asset was accepted as current.");
        const auto second = fixture.directory / "retry";
        fs::create_directory(second);
        const auto stale = cli::prepare_focused_stage(snapshot, root, second, options);
        require(stale.exit_code == 5 && !stale.prepared && fs::is_empty(second),
                "Stale focused preparation published resources.");
        if (argc == 3) {
            Fixture world(argv[2]);
            const auto world_root = world.directory / "project";
            const auto world_session = authoring::ProjectSession::open_editor(world_root, error);
            require(world_session != nullptr, error);
            const auto world_snapshot = world_session->prepare_focused_working(0, "stage", "world");
            require(world_snapshot.accepted, world_snapshot.error);
            options.id = "world";
            const auto world_result = cli::prepare_focused_stage(
                world_snapshot, world_root, world.directory / "private", options);
            diagnostics.clear();
            for (const auto& item : world_result.diagnostics)
                diagnostics += item.message + "\n";
            require(world_result.prepared.has_value(), diagnostics);
            const auto& data = world_result.prepared->request_wire.at("data");
            require(data.at("stages").size() == 1 &&
                        data.at("stages").at(0).at("space") == "world-3d" &&
                        data.at("layouts").size() == 1 &&
                        data.at("layouts").at(0).at("layoutId") == "monitor" &&
                        !data.at("layouts").at(0).at("rml").at("text").as<std::string>().empty(),
                    "World Stage omitted its integral LayoutSurface document.");
            const auto layout_snapshot =
                world_session->prepare_focused_working(0, "layout", "monitor");
            require(layout_snapshot.accepted, layout_snapshot.error);
            require(!layout_snapshot.owners.contains("stages/world"),
                    "Standalone Layout admitted its unrelated containing Stage.");
            const auto layout_dir = world.directory / "standalone-layout";
            fs::create_directory(layout_dir);
            options.id = "monitor";
            options.subject = "layout";
            options.time_ms = 750;
            const auto layout_result =
                cli::prepare_focused_stage(layout_snapshot, world_root, layout_dir, options);
            diagnostics.clear();
            for (const auto& item : layout_result.diagnostics)
                diagnostics += item.message + "\n";
            require(layout_result.prepared.has_value(), diagnostics);
            const auto& wire = layout_result.prepared->request_wire;
            require(wire.at("kind") == "layout-preview" &&
                        wire.at("data").at("layoutId") == "monitor" &&
                        wire.at("data").at("sampleTimeMs") == 750 &&
                        wire.at("data").contains("localization") &&
                        !wire.at("data").contains("stages"),
                    "Standalone Layout did not retain its native subject and fixed context.");
            const auto live_dir = world.directory / "live-layout";
            fs::create_directory(live_dir);
            cli::FocusedStageOptions live{.id = "monitor", .request_id = "live-layout"};
            live.subject = "layout";
            live.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto live_snapshot =
                world_session->prepare_focused_working(0, "layout", "monitor", "", {}, true);
            require(live_snapshot.accepted, live_snapshot.error);
            const auto live_layout =
                cli::prepare_focused_stage(live_snapshot, world_root, live_dir, live);
            require(live_layout.prepared.has_value(),
                    live_layout.diagnostics.empty() ? "Interactive Layout failed."
                                                    : live_layout.diagnostics.front().message);
            const auto& live_data = live_layout.prepared->request_wire.at("data");
            require(!live_data.contains("sampleTimeMs") && !live_data.contains("localization") &&
                        !live_data.contains("typography") &&
                        live_data.at("script").at("enabled") == true &&
                        live_data.at("sourceUrl") ==
                            "project:/__noveltea_inline_layout_monitor.rml" &&
                        live_data.at("rml").at("text").as<std::string>().find("onclick") !=
                            std::string::npos &&
                        live_data.at("cursors").at("hotspotCursor") == "pointer",
                    "Live Layout lost interactive source, event behavior or cursor settings.");
        }
        std::cout << "Focused Stage preparation certification passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
