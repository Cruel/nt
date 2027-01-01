#include "tooling_native_c.h"
#include "tooling_native_project_asset.hpp"
#include "tooling_native_project_shader_validation.hpp"
#include "native_authoring_resources.hpp"
#include "native_authoring_messages.hpp"
#include "native_authoring_shared.hpp"
#include "native_authoring_programs.hpp"
#include "native_compiled_project_save_contract.hpp"
#include "native_compiled_project.hpp"
#include "native_runtime_artifact.hpp"
#include "native_runtime_physical.hpp"
#include "native_runtime_preparation_profile.hpp"
#include "native_runtime_media.hpp"
#include "source_authority.hpp"
#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/save_state.hpp>
#include <noveltea/core/save_state_codec.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/prepared_model_paths.hpp>
#include <noveltea/runtime/runtime_executor.hpp>
#include <noveltea/presentation/runtime_presentation_model.hpp>
#include <noveltea/script/script_runtime.hpp>
#include "fake_script_source.hpp"
#include <noveltea/core/json_access.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
using Json = jsoncons::json;
void require(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}
void write(const std::filesystem::path& path, std::string_view data)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(data.data(), static_cast<std::streamsize>(data.size()));
    require(static_cast<bool>(stream), "Could not write fixture file.");
}
std::string read(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
Json invoke(std::uint64_t (*operation)(const std::uint8_t*, std::uint64_t, std::uint8_t*,
                                       std::uint64_t),
            const Json& value)
{
    const auto input = noveltea::core::json_access::dump(value);
    std::vector<std::uint8_t> output(32 * 1024 * 1024);
    const auto count = operation(reinterpret_cast<const std::uint8_t*>(input.data()), input.size(),
                                 output.data(), output.size());
    require(count < output.size(), "Runtime cache C ABI response is too large.");
    return noveltea::core::json_access::parse(
               std::string_view(reinterpret_cast<const char*>(output.data()),
                                static_cast<std::size_t>(count)))
        .value();
}

void certify_working_model_cache(const std::filesystem::path& root,
                                 const std::filesystem::path& fixture)
{
    namespace fs = std::filesystem;
    using namespace noveltea;
    const auto project_root = root / "model-cache-project";
    const auto cache_root = root / "model-cache-physical";
    fs::create_directories(project_root);
    fs::create_directories(cache_root);
    // Convert a real Model Reference GLB into glTF plus an external buffer
    // to prove that the cache key covers dependencies, not just the root.
    const auto glb = read(fixture / "assets/models/static-multimaterial.glb");
    const auto u32 = [&](std::size_t offset) {
        std::uint32_t value = 0;
        for (unsigned i = 0; i < 4; ++i)
            value |= static_cast<std::uint32_t>(static_cast<unsigned char>(glb.at(offset + i)))
                     << (i * 8);
        return value;
    };
    const auto json_size = u32(12);
    auto model = noveltea::core::json_access::parse(glb.substr(20, json_size)).value();
    const auto bin_offset = 20 + json_size;
    auto buffer = glb.substr(bin_offset + 8, u32(bin_offset));
    const std::string source = "assets/model.gltf";
    const std::string dependency = "assets/geometry.bin";
    model["buffers"][0]["uri"] = "geometry.bin";
    write(project_root / source, noveltea::core::json_access::dump(model));
    write(project_root / dependency, buffer);
    Json admitted = Json::object(
        {{"project",
          jsoncons::json::object(
              {{"settings", Json::object()},
               {"assets",
                jsoncons::json::object(
                    {{"probe",
                      jsoncons::json::object(
                          {{"data",
                            jsoncons::json::object(
                                {{"kind", "model"},
                                 {"source", jsoncons::json::object({{"path", source}})},
                                 {"modelDependencies", Json::array({dependency})}})}})}})}})},
         {"sourceRevisions",
          jsoncons::json::object(
              {{source, authoring::exact_source_revision(noveltea::core::json_access::dump(model))},
               {dependency, authoring::exact_source_revision(buffer)}})}});
    const auto runtime_path = core::prepared_model_path("probe");
    const Json package_file = Json::object({{"source", (project_root / source).generic_string()},
                                            {"packagePath", runtime_path},
                                            {"storage", "auto"}});
    auto entry = package_file;
    entry["assetId"] = "probe";
    entry["kind"] = "model";
    const Json artifact = Json::object(
        {{"schema", "noveltea.prepared-runtime-artifact"},
         {"fileEntries", Json::array({entry})},
         {"packageOptions", jsoncons::json::object({{"fileEntries", Json::array({package_file})},
                                                    {"textEntries", Json::array()}})},
         {"manifestPreview", jsoncons::json::object({{"entryCount", 1}})}});
    cli::WorkingRuntimeModelCache cache;
    const std::map<std::string, std::string> overlays;
    std::set<std::string> deletions;
    const cli::WorkingRuntimePhysicalInputs inputs{
        fs::canonical(cache_root), overlays, deletions, {}, &cache};
    const auto prepare = [&](std::uint64_t imports, std::uint64_t hits, bool valid = true) {
        cli::RuntimePreparationProfile profile;
        cli::RuntimePreparationProfileScope scope(&profile);
        const auto result = cli::prepare_native_runtime_physical(
            artifact, admitted, fs::canonical(project_root).generic_string(), {}, &inputs);
        if (noveltea::core::json_access::value_or(result, "status", std::string("")) !=
            (valid ? "prepared" : "blocked"))
            throw std::runtime_error("Model cache preparation: " +
                                     noveltea::core::json_access::dump(result));
        Json work = Json::object();
        profile.append(work);
        require(work.at("runtimeModelImports") == imports &&
                    work.at("runtimeModelCacheHits") == hits,
                "Model cache must import only changed or missing inputs.");
        return result;
    };
    const auto first = prepare(1, 0);
    const auto first_file = (first.at("artifact").at("fileEntries")).at(0);
    const auto first_path = first_file.at("source").as<std::string>();
    const auto first_bytes = read(first_path);
    require(prepare(0, 1) == first, "Compatible Model preparation must reuse exact outputs.");
    // Change a position value in the external buffer without changing its
    // topology, so the root glTF and all other dependency keys stay constant.
    const auto& accessor = model.at("accessors").at(0);
    const auto& view = model.at("bufferViews").at(accessor.at("bufferView").as<std::size_t>());
    const auto position =
        noveltea::core::json_access::value_or(view, "byteOffset", std::size_t{}) +
        noveltea::core::json_access::value_or(accessor, "byteOffset", std::size_t{});
    const auto original_buffer = buffer;
    // IEEE-754 little-endian float 0.25.
    buffer.replace(position, 4, std::string("\0\0\x80\x3e", 4));
    require(buffer != original_buffer, "Expected a distinct Model dependency revision.");
    write(project_root / dependency, buffer);
    prepare(0, 0, false);
    admitted["sourceRevisions"][dependency] = authoring::exact_source_revision(buffer);
    const auto changed = prepare(1, 0);
    require((changed.at("artifact").at("fileEntries")).at(0).at("expectedSha256") !=
                    first_file.at("expectedSha256") &&
                read(first_path) == first_bytes,
            "Changed Model buffer must produce new bytes without replacing older cache content.");
    require(prepare(0, 1) == changed, "Changed Model generation must be reusable.");
    deletions.insert(dependency);
    prepare(0, 0, false);
    deletions.clear();
    fs::remove_all(cache_root);
    fs::create_directory(cache_root);
    require(prepare(1, 0) == changed, "Model cache rollover must regenerate missing outputs.");
    fs::remove_all(project_root);
    fs::remove_all(cache_root);
}
} // namespace
int main(int argc, char** argv)
{
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--source-revision") {
            const auto path = std::filesystem::path(argv[2]);
            require(std::filesystem::is_regular_file(path), "Expected a fixture source file.");
            std::cout << noveltea::core::json_access::dump(
                             Json(noveltea::authoring::exact_source_revision(read(path))))
                      << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--assemble-admitted-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            const auto result = noveltea::cli::prepare_native_runtime_artifact(
                request.at("project"), request.at("compiledProject"),
                request.at("referencedAssetIds"), request.at("profile"),
                request.at("materialEffectiveInputs"),
                noveltea::core::json_access::value_or(request, "projectRoot", std::string{}));
            std::cout << noveltea::core::json_access::dump(result) << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--prepare-physical-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            const auto started = std::chrono::steady_clock::now();
            const auto cancel_after =
                noveltea::core::json_access::value_or(request, "cancelAfterMs", -1);
            const auto result = noveltea::cli::prepare_native_runtime_physical(
                request.at("artifact"), request, request.at("projectRoot").as<std::string>(),
                [&]() {
                    return noveltea::core::json_access::value_or(request, "cancelled", false) ||
                           (cancel_after >= 0 && std::chrono::steady_clock::now() - started >=
                                                     std::chrono::milliseconds(cancel_after));
                });
            std::cout << noveltea::core::json_access::dump(result) << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--prepare-native-media-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            Json artifact = Json::object(
                {{"fileEntries", Json::array()},
                 {"diagnostics", Json::array()},
                 {"packageOptions", jsoncons::json::object({{"fileEntries", Json::array()},
                                                            {"textEntries", Json::array()}})},
                 {"manifestPreview",
                  jsoncons::json::object({{"entryCount", 0}, {"assetCount", 0}})}});
            noveltea::cli::prepare_native_runtime_media(
                artifact, request.at("project"), request.at("sourceRevisions"),
                std::filesystem::path(request.at("projectRoot").as<std::string>()), {});
            std::cout << noveltea::core::json_access::dump(artifact) << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--write-native-package-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            std::cout << noveltea::core::json_access::dump(
                             invoke(noveltea_tooling_export_package_json,
                                    noveltea::core::json_access::parse(input).value()))
                      << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--compile-admitted-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto admitted = noveltea::core::json_access::parse(input).value();
            const auto compiled =
                admitted.contains("admittedProject")
                    ? noveltea::cli::compile_native_compiled_project(
                          admitted.at("admittedProject"), &admitted.at("sourceRevisions"),
                          admitted.contains("projectRoot")
                              ? noveltea::cli::pinned_controller_source_reader(
                                    admitted.at("projectRoot").as<std::string>(),
                                    admitted.at("sourceRevisions"))
                              : noveltea::cli::ControllerSourceReader{},
                          admitted.contains("projectRoot")
                              ? noveltea::cli::pinned_model_attachment_lowerer(
                                    admitted.at("admittedProject"),
                                    admitted.at("projectRoot").as<std::string>(),
                                    admitted.at("sourceRevisions"))
                              : noveltea::cli::ModelAttachmentLowerer{})
                    : noveltea::cli::compile_native_compiled_project(admitted);
            std::cout << noveltea::core::json_access::dump(compiled) << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--save-contract-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            const auto* revisions =
                request.contains("sourceRevisions") ? &request.at("sourceRevisions") : nullptr;
            std::cout << noveltea::core::json_access::dump(
                             Json(noveltea::cli::compiled_project_save_contract(
                                 request.at("compiledProject"), revisions)))
                      << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--message-ids-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto messages = noveltea::cli::lower_authoring_messages(
                noveltea::core::json_access::parse(input).value());
            std::cout << noveltea::core::json_access::dump(messages.ids) << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--lower-condition-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            std::cout << noveltea::core::json_access::dump(noveltea::cli::lower_gameplay_condition(
                             noveltea::core::json_access::parse(input).value()))
                      << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--lower-command-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            const auto& project = request.at("project");
            const auto messages = noveltea::cli::lower_authoring_messages(project);
            std::cout << noveltea::core::json_access::dump(noveltea::cli::lower_gameplay_command(
                             project, messages, request.at("command"), "/command"))
                      << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--exercise-compiled-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto candidate = noveltea::core::json_access::parse(input).value();
            const auto decoded = noveltea::core::decode_compiled_project(
                candidate, "native-gameplay-execution-parity");
            require(static_cast<bool>(decoded), "Native gameplay candidate could not decode.");
            const auto& project = decoded.value();
            noveltea::test_support::MemoryScriptSource sources;
            noveltea::script::ScriptRuntime scripts;
            require(static_cast<bool>(scripts.initialize({&sources})),
                    "Runtime Script port could not initialize.");
            noveltea::presentation::RuntimePresentationModel presentation;
            auto created =
                noveltea::runtime::RuntimeExecutor::create(project, scripts, presentation);
            require(static_cast<bool>(created), "Runtime Executor could not initialize.");
            auto& executor = *created.value();
            for (const auto stage : {noveltea::core::RoomTransitionStage::BeforeEnter,
                                     noveltea::core::RoomTransitionStage::CommitRoomSwitch,
                                     noveltea::core::RoomTransitionStage::AfterEnter,
                                     noveltea::core::RoomTransitionStage::Complete})
                require(static_cast<bool>(executor.flow().advance_room_transition(stage)),
                        "Could not advance the initial Room transition.");
            require(static_cast<bool>(executor.flow().complete_room_transition()),
                    "Could not complete the initial Room transition.");
            const auto room_id = candidate.at("entrypoint").at("room").at("id").as<std::string>();
            const auto room = noveltea::core::RoomId::create(room_id);
            const auto verb = noveltea::core::VerbId::create("probe");
            const auto slot = noveltea::core::VerbSlotId::create("subject");
            const auto subject =
                noveltea::core::InteractableInstanceId::create("offer-rule-derived");
            const auto interaction = noveltea::core::InteractionId::create("commands-discovery");
            const auto rule = noveltea::core::InteractionRuleId::create("rule-derived-probe");
            require(room && verb && slot && subject && interaction && rule,
                    "Invalid Feature Lab runtime execution witness identities.");
            noveltea::core::InteractionInvocationContext invocation{
                verb.value(),
                room.value(),
                {{slot.value(),
                  noveltea::core::compiled::InteractableInteractionSubject{subject.value()}}}};
            noveltea::core::InteractionProgramRef interaction_program =
                noveltea::core::InteractionRuleProgramRef{interaction.value(), rule.value()};
            require(static_cast<bool>(executor.flow().start_interaction(
                        std::move(invocation), std::move(interaction_program))),
                    "Could not start native-lowered Interaction program.");
            const auto interaction_result = executor.run_until_blocked(32, "en");
            require(!std::holds_alternative<noveltea::core::FlowFaultOutcome>(interaction_result),
                    "Native Interaction execution faulted.");
            const auto property = noveltea::core::PropertyId::create("commands-result");
            require(static_cast<bool>(property), "Missing Feature Lab property identity.");
            const auto value = executor.gateway().global_property(property.value());
            require(value &&
                        value.value() == noveltea::core::RuntimeValue{std::string("rule-derived")},
                    "Native Interaction did not execute set-global-property.");

            Json dialogue_wire = candidate;
            dialogue_wire["entrypoint"] = jsoncons::json::object(
                {{"kind", "dialogue"},
                 {"dialogue",
                  jsoncons::json::object({{"kind", "dialogue"}, {"id", "active-text"}})}});
            const auto dialogue_decoded = noveltea::core::decode_compiled_project(
                dialogue_wire, "native-dialogue-execution-parity");
            require(static_cast<bool>(dialogue_decoded), "Native Dialogue wire could not decode.");
            auto dialogue_created = noveltea::runtime::RuntimeExecutor::create(
                dialogue_decoded.value(), scripts, presentation);
            require(static_cast<bool>(dialogue_created), "Dialogue Executor could not initialize.");
            auto& dialogue_executor = *dialogue_created.value();
            const auto dialogue_result = dialogue_executor.run_until_blocked(32, "en");
            require(!std::holds_alternative<noveltea::core::FlowFaultOutcome>(dialogue_result),
                    "Native Dialogue runtime execution faulted.");
            require(!dialogue_executor.state().flow_stack().empty() &&
                        std::holds_alternative<noveltea::core::DialogueFrame>(
                            dialogue_executor.state().flow_stack().back()),
                    "Native Dialogue did not enter the authored Dialogue graph.");
            std::cout << noveltea::core::json_access::dump(Json(Json::object(
                             {{"dialogueExecuted", true}, {"interactionExecuted", true}})))
                      << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--verify-compiled-stdin") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto project = noveltea::core::json_access::parse(input).value();
            const auto decoded =
                noveltea::core::decode_compiled_project(project, "compiled-project-parity");
            if (!decoded) {
                Json diagnostics = Json::array();
                for (const auto& item : decoded.error())
                    diagnostics.push_back(jsoncons::json::object({{"code", item.code},
                                                                  {"path", item.json_pointer},
                                                                  {"message", item.message}}));
                std::cout << noveltea::core::json_access::dump(Json(
                                 Json::object({{"verified", false}, {"diagnostics", diagnostics}})))
                          << '\n';
            } else {
                std::cout << noveltea::core::json_access::dump(Json(Json::object(
                                 {{"verified", true},
                                  {"saveContract",
                                   noveltea::cli::compiled_project_save_contract(project)}})))
                          << '\n';
            }
            return 0;
        }
        if (argc == 3 && std::string_view(argv[2]) == "--create-small") {
            const auto root = std::filesystem::absolute(argv[1]).string();
            const auto create = invoke(noveltea_tooling_native_project_commands_json,
                                       Json(Json::object({{"action", "project-create"},
                                                          {"projectRoot", root},
                                                          {"name", "Small Parity"}})));
            require(noveltea::core::json_access::value_or(create, "ok", false),
                    "Could not create native Project fixture.");
            for (const auto& [collection, id] :
                 {std::pair{"rooms", "starting-room"}, std::pair{"variables", "zeta"},
                  std::pair{"variables", "alpha"}, std::pair{"maps", "overview"}}) {
                const auto added = invoke(noveltea_tooling_native_project_commands_json,
                                          Json(Json::object({{"action", "entity-create"},
                                                             {"projectRoot", root},
                                                             {"collection", collection},
                                                             {"id", id},
                                                             {"dryRun", false}})));
                require(noveltea::core::json_access::value_or(added, "ok", false),
                        "Could not add native Project fixture record.");
            }
            std::cout << noveltea::core::json_access::dump(Json(Json::object({{"created", true}})))
                      << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[2]) == "--emit-native-compiled") {
            const auto fixture = std::filesystem::absolute(argv[1]);
            const auto prepare = [&]() {
                return invoke(noveltea_tooling_native_project_commands_json,
                              Json(Json::object({{"action", "shader-preparation"},
                                                 {"projectRoot", fixture.string()}})));
            };
            const auto source = prepare();
            if (!noveltea::core::json_access::value_or(source, "ok", false)) {
                std::cout << noveltea::core::json_access::dump(Json(Json::object(
                                 {{"ok", false},
                                  {"diagnostics",
                                   noveltea::core::json_access::value_or(
                                       source, "projectDiagnostics", Json(Json::array()))}})))
                          << '\n';
                return 0;
            }
            try {
                const auto wire = noveltea::cli::compile_native_compiled_project(
                    source.at("project"), &source.at("sourceRevisions"),
                    noveltea::cli::pinned_controller_source_reader(fixture,
                                                                   source.at("sourceRevisions")),
                    noveltea::cli::pinned_model_attachment_lowerer(source.at("project"), fixture,
                                                                   source.at("sourceRevisions")));
                const auto current = prepare();
                if (!noveltea::core::json_access::value_or(current, "ok", false) ||
                    current.at("sourceGeneration") != source.at("sourceGeneration") ||
                    current.at("sourceRevisions") != source.at("sourceRevisions") ||
                    current.at("project") != source.at("project"))
                    throw std::runtime_error("at /sourceGeneration: Native Project generation "
                                             "changed during compilation.");
                std::cout << noveltea::core::json_access::dump(Json(Json::object(
                                 {{"ok", true},
                                  {"compiledProject", wire},
                                  {"canonicalJson", noveltea::core::json_access::dump(wire)},
                                  {"sourceGeneration", source.at("sourceGeneration")},
                                  {"sourceRevisions", source.at("sourceRevisions")}})))
                          << '\n';
            } catch (const std::exception& error) {
                std::string message = error.what();
                std::string path = "/compiler";
                if (message.starts_with("at /")) {
                    if (const auto delimiter = message.find(": "); delimiter != std::string::npos) {
                        path = message.substr(3, delimiter - 3);
                        message.erase(0, delimiter + 2);
                    }
                }
                std::cout << noveltea::core::json_access::dump(Json(
                                 Json::object({{"ok", false},
                                               {"diagnostics", Json::array({jsoncons::json::object(
                                                                   {{"code", "native.compiler"},
                                                                    {"severity", "error"},
                                                                    {"path", path},
                                                                    {"message", message}})})}})))
                          << '\n';
            }
            return 0;
        }
        if (argc == 3 && (std::string_view(argv[2]) == "--emit-native-prepared" ||
                          std::string_view(argv[2]) == "--emit-native-physical" ||
                          std::string_view(argv[2]) == "--emit-native-runtime-semantic")) {
            const bool physical = std::string_view(argv[2]) == "--emit-native-physical";
            const bool semantic = std::string_view(argv[2]) == "--emit-native-runtime-semantic";
            const auto fixture = std::filesystem::absolute(argv[1]);
            const auto prepare = [&]() {
                return invoke(noveltea_tooling_native_project_commands_json,
                              Json(Json::object({{"action", "runtime-package-preparation"},
                                                 {"projectRoot", fixture.string()}})));
            };
            const auto source = prepare();
            if (!noveltea::core::json_access::value_or(source, "ok", false)) {
                std::cout << noveltea::core::json_access::dump(Json(Json::object(
                                 {{"status", "blocked"},
                                  {"diagnostics",
                                   noveltea::core::json_access::value_or(
                                       source, "projectDiagnostics", Json(Json::array()))},
                                  {"error",
                                   noveltea::core::json_access::value_or(
                                       source, "error", std::string("Native admission failed"))}})))
                          << '\n';
                return 0;
            }
            try {
                const auto compiled =
                    physical || semantic
                        ? noveltea::tooling::compile_pinned_runtime_semantics(
                              source.at("project"), source.at("sourceRevisions"),
                              source.at("materialEffectiveInputs"), source.at("profile"), fixture)
                        : noveltea::cli::compile_native_compiled_project(
                              source.at("project"), &source.at("sourceRevisions"),
                              noveltea::cli::pinned_controller_source_reader(
                                  fixture, source.at("sourceRevisions")),
                              noveltea::cli::pinned_model_attachment_lowerer(
                                  source.at("project"), fixture, source.at("sourceRevisions")));
                if (semantic) {
                    const auto current = prepare();
                    require(noveltea::core::json_access::value_or(current, "ok", false) &&
                                current.at("sourceGeneration") == source.at("sourceGeneration") &&
                                current.at("sourceRevisions") == source.at("sourceRevisions") &&
                                current.at("project") == source.at("project"),
                            "Native semantic source generation changed.");
                    std::cout << noveltea::core::json_access::dump(Json(
                                     Json::object({{"ok", true}, {"compiledProject", compiled}})))
                              << '\n';
                    return 0;
                }
                auto result = noveltea::cli::prepare_native_runtime_artifact(
                    source.at("project"), compiled, source.at("referencedAssetIds"),
                    source.at("profile"), source.at("materialEffectiveInputs"),
                    physical ? fixture.string() : std::string{});
                if (physical && noveltea::core::json_access::value_or(
                                    result, "status", std::string("")) == "prepared") {
                    result = noveltea::cli::prepare_native_runtime_physical(
                        result.at("artifact"), source, fixture.string());
                }
                const auto current = prepare();
                if (!noveltea::core::json_access::value_or(current, "ok", false) ||
                    current.at("sourceGeneration") != source.at("sourceGeneration") ||
                    current.at("sourceRevisions") != source.at("sourceRevisions") ||
                    current.at("project") != source.at("project"))
                    throw std::runtime_error("at /sourceGeneration: Native Project generation "
                                             "changed during preparation.");
                result["project"] = source.at("project");
                result["sourceRevisions"] = source.at("sourceRevisions");
                result["referencedAssetIds"] = source.at("referencedAssetIds");
                result["materialEffectiveInputs"] = source.at("materialEffectiveInputs");
                if (physical)
                    result["admitted"] = source;
                std::cout << noveltea::core::json_access::dump(result) << '\n';
            } catch (const std::exception& error) {
                std::cout << noveltea::core::json_access::dump(Json(Json::object(
                                 {{"status", "blocked"},
                                  {"diagnostics", Json::array({jsoncons::json::object(
                                                      {{"code", "native.artifact"},
                                                       {"severity", "error"},
                                                       {"path", "/artifact"},
                                                       {"message", error.what()}})})}})))
                          << '\n';
            }
            return 0;
        }
        if (argc == 3 && std::string_view(argv[2]) == "--emit-parity") {
            const auto fixture = std::filesystem::absolute(argv[1]);
            const auto prepared = invoke(noveltea_tooling_native_project_commands_json,
                                         Json(Json::object({{"action", "shader-preparation"},
                                                            {"projectRoot", fixture.string()}})));
            if (!noveltea::core::json_access::value_or(prepared, "ok", false)) {
                Json diagnostics = noveltea::core::json_access::value_or(
                    prepared, "projectDiagnostics", Json(Json::array()));
                if (diagnostics.empty())
                    diagnostics.push_back(jsoncons::json::object(
                        {{"code", "native.project.admission"},
                         {"severity", "error"},
                         {"path", "/"},
                         {"message", noveltea::core::json_access::value_or(
                                         prepared, "error", std::string("Admission failed"))}}));
                std::cout << noveltea::core::json_access::dump(Json(Json::object(
                                 {{"ok", false}, {"diagnostics", std::move(diagnostics)}})))
                          << '\n';
                return 0;
            }
            try {
                const auto& project = prepared.at("project");
                const auto messages = noveltea::cli::lower_authoring_messages(project);
                const auto resources =
                    noveltea::cli::lower_static_authoring_resources(messages.lowered_project);
                Json identity = noveltea::cli::lower_static_authoring_identity(project);
                identity["globalProperties"] =
                    noveltea::cli::lower_authoring_global_properties(project, messages);
                identity.erase("unresolvedMessageVariables");
                identity["messages"] =
                    jsoncons::json::object({{"ids", messages.ids},
                                            {"sourceEntries", messages.source_entries},
                                            {"catalogs", messages.translated_entries},
                                            {"compiledTexts", messages.compiled_texts},
                                            {"managedSources", messages.rewritten_sources},
                                            {"rmlSources", messages.rewritten_rml}});
                identity["resources"] = resources;
                identity["shared"] = noveltea::cli::lower_dialogue_interaction_programs(
                    project, messages,
                    noveltea::cli::lower_room_scene_programs(
                        project, messages,
                        noveltea::cli::lower_shared_authoring_project(project, messages)));
                // Deliberately distinguish compiler omissions from supported-family
                // agreement: this is not a publishable Compiled Project.
                static const Json unsupported = Json::array(
                    {"localization.metadata", "flowPrediction", "saveContract-production"});
                std::cout << noveltea::core::json_access::dump(Json(Json::object(
                                 {{"ok", true},
                                  {"project", project},
                                  {"sourceGeneration", prepared.at("sourceGeneration")},
                                  {"sourceRevisions", prepared.at("sourceRevisions")},
                                  {"referencedAssetIds", prepared.at("referencedAssetIds")},
                                  {"cliDiagnostics",
                                   noveltea::core::json_access::value_or(prepared, "cliDiagnostics",
                                                                         Json(Json::array()))},
                                  {"loweringDiagnostics", Json::array()},
                                  {"native", std::move(identity)},
                                  {"unsupportedFamilies", unsupported}})))
                          << '\n';
            } catch (const std::exception& error) {
                const bool missing_entrypoint =
                    (!prepared.at("project").contains("entrypoint") ||
                     prepared.at("project").at("entrypoint").is_null()) &&
                    std::string_view(error.what()) == "Native Project entrypoint kind is invalid.";
                std::string message = error.what();
                std::string pointer = "/compiler";
                if (message.starts_with("at /")) {
                    if (const auto separator = message.find(": "); separator != std::string::npos) {
                        pointer = message.substr(3, separator - 3);
                        message.erase(0, separator + 2);
                    }
                }
                std::cout
                    << noveltea::core::json_access::dump(Json(Json::object(
                           {{"ok", false},
                            {"project", prepared.at("project")},
                            {"diagnostics",
                             Json::array({jsoncons::json::object(
                                 {{"code", missing_entrypoint ? "COMPILER_ENTRYPOINT_REQUIRED"
                                                              : "native.lowering"},
                                  {"severity", "error"},
                                  {"path", missing_entrypoint ? "/entrypoint" : pointer},
                                  {"message", missing_entrypoint
                                                  ? "A Room, Scene, or Dialogue entrypoint is "
                                                    "required for compiled gameplay."
                                                  : message}})})}})))
                    << '\n';
            }
            return 0;
        }
        if (argc == 3 && std::string_view(argv[2]) == "--emit-normalized-project") {
            const auto prepared = invoke(
                noveltea_tooling_native_project_commands_json,
                Json(Json::object({{"action", "shader-preparation"},
                                   {"projectRoot", std::filesystem::absolute(argv[1]).string()}})));
            require(noveltea::core::json_access::value_or(prepared, "ok", false),
                    "Native Project admission failed.");
            std::cout << noveltea::core::json_access::dump(prepared.at("project")) << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[2]) == "--certify-resources") {
            const auto fixture = std::filesystem::absolute(argv[1]);
            const auto source = invoke(noveltea_tooling_native_project_commands_json,
                                       Json(Json::object({{"action", "shader-preparation"},
                                                          {"projectRoot", fixture.string()}})));
            require(noveltea::core::json_access::value_or(source, "ok", false),
                    "Native Project admission failed.");
            const auto partial =
                noveltea::cli::lower_static_authoring_resources(source.at("project"));
            const auto cache = fixture / ".noveltea/cache/runtime";
            const auto generation = read(cache / "current");
            const auto original =
                cache / "generations" / generation.substr(0, generation.find_first_of("\r\n"));
            const auto artifact =
                noveltea::core::json_access::parse(read(original / "artifact.json")).value();
            const auto& expected = artifact.at("compiledProject").at("resources");
            const auto identity =
                noveltea::cli::lower_static_authoring_identity(source.at("project"));
            const auto messages = noveltea::cli::lower_authoring_messages(source.at("project"));
            for (const auto* key : {"project", "bootstrapModule", "entrypoint"})
                require(identity.at(key) == artifact.at("compiledProject").at(key),
                        "Native compiled Project identity differs from Feature Lab.");
            Json actual_globals = Json::array();
            for (const auto& property :
                 (artifact.at("compiledProject").at("properties")).array_range())
                if (noveltea::core::json_access::value_or(property, "scope", std::string("")) ==
                    "global")
                    actual_globals.push_back(property);
            require(noveltea::cli::lower_authoring_global_properties(source.at("project"),
                                                                     messages) == actual_globals,
                    "Native global Variables and Message IDs differ from Feature Lab.");
            require(partial.at("scripts") == expected.at("scripts"),
                    "Native Script resources differ from compiled Feature Lab.");
            require(partial.at("animations") == expected.at("animations"),
                    "Native Animation resources differ from compiled Feature Lab.");
            const auto& native_assets = partial.at("assets");
            for (const auto& asset : (expected.at("assets")).array_range()) {
                auto found = std::find_if(
                    (native_assets).array_range().begin(), (native_assets).array_range().end(),
                    [&](const Json& item) { return item.at("id") == asset.at("id"); });
                require(found != (native_assets).array_range().end(),
                        "Compiled runtime Asset is absent from native lowering.");
                for (const auto* key : {"kind", "path", "aliases"}) {
                    require(found->at(key) == asset.at(key),
                            "Native Asset source identity differs from compiled Feature Lab.");
                }
                if (noveltea::core::json_access::value_or(asset, "kind", std::string("")) ==
                    "image") {
                    for (const auto* key : {"sampling", "width", "height"})
                        require(found->at(key) == asset.at(key),
                                "Native image metadata differs from compiled Feature Lab.");
                }
            }
            std::cout << "Native Feature Lab Asset, Animation, Script lowering PASSED\n";
            return 0;
        }
        require(argc == 2, "Usage: runtime-cache-publish-certify <fixture-directory>");
        const auto fixture = std::filesystem::path(argv[1]);
        const auto root =
            std::filesystem::temp_directory_path() /
            ("noveltea-native-cache-publish-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        struct Cleanup {
            std::filesystem::path path;
            ~Cleanup()
            {
                std::error_code ignored;
                std::filesystem::remove_all(path, ignored);
            }
        } cleanup{root};
        const auto small_source =
            std::filesystem::is_directory(fixture.parent_path() / "spatial-reference-a")
                ? (fixture.parent_path() / "spatial-reference-a")
                : fixture;
        std::filesystem::copy(small_source, root, std::filesystem::copy_options::recursive);
        std::filesystem::remove_all(root / ".noveltea");
        const auto baseline_project_yaml = read(root / "project.yaml");
        const auto source = invoke(noveltea_tooling_native_project_commands_json,
                                   Json(Json::object({{"action", "runtime-package-preparation"},
                                                      {"projectRoot", root.string()}})));
        require(noveltea::core::json_access::value_or(source, "ok", false),
                "Small cache-publish fixture runtime-package-preparation failed.");
        noveltea::cli::NativeMessageWorkflowEvidence workflow;
        const auto compiled = noveltea::cli::compile_native_compiled_project(
            source.at("project"), &source.at("sourceRevisions"),
            noveltea::cli::pinned_controller_source_reader(root, source.at("sourceRevisions")),
            noveltea::cli::pinned_model_attachment_lowerer(source.at("project"), root,
                                                           source.at("sourceRevisions")),
            nullptr, nullptr, nullptr, {}, &workflow);
        auto prepared = noveltea::cli::prepare_native_runtime_artifact(
            source.at("project"), compiled, source.at("referencedAssetIds"), source.at("profile"),
            source.at("materialEffectiveInputs"), root.string());
        require(noveltea::core::json_access::value_or(prepared, "status", std::string("")) ==
                    "prepared",
                "Small cache-publish fixture artifact preparation failed.");
        require(noveltea::cli::prepare_native_runtime_artifact(
                    source.at("project"), compiled, source.at("referencedAssetIds"),
                    source.at("profile"), source.at("materialEffectiveInputs"), root.string(),
                    nullptr, {}, {}, &workflow) == prepared,
                "Retained workflow evidence must produce identical artifact and diagnostics.");
        {
            namespace fs = std::filesystem;
            const auto private_cache = fs::canonical(root) / ".working-physical-test";
            fs::create_directory(private_cache);
            const std::string relative = "scripts/bootstrap.lua";
            const auto saved_bytes = read(root / relative);
            const auto dirty_bytes = saved_bytes + "\n-- unsaved runtime source\n";
            const auto digest = [](const std::string& bytes) {
                return "sha256:" + noveltea::core::sha256_hex(
                                       std::as_bytes(std::span(bytes.data(), bytes.size())));
            };
            auto working_source = source;
            working_source["sourceRevisions"][relative] =
                noveltea::authoring::exact_source_revision(dirty_bytes);
            std::map<std::string, std::string> overlays{{relative, dirty_bytes}};
            std::set<std::string> deletions;
            const noveltea::cli::WorkingRuntimePhysicalInputs working{private_cache, overlays,
                                                                      deletions};
            const auto result = noveltea::cli::prepare_native_runtime_physical(
                prepared.at("artifact"), working_source, root.string(), {}, &working);
            if (noveltea::core::json_access::value_or(result, "status", std::string("")) !=
                "prepared")
                throw std::runtime_error(
                    "Working physical preparation must read an admitted unsaved script: " +
                    noveltea::core::json_access::dump(result));
            std::string pinned_source;
            for (const auto* entries :
                 {&result.at("artifact").at("fileEntries"),
                  &result.at("artifact").at("packageOptions").at("fileEntries")}) {
                const auto found = std::find_if(
                    (*entries).array_range().begin(), (*entries).array_range().end(),
                    [&](const Json& entry) { return entry.at("packagePath") == relative; });
                require(found != (*(entries)).array_range().end() &&
                            found->at("expectedSha256") == digest(dirty_bytes),
                        "Both physical manifests must pin the dirty source digest.");
                const auto path = found->at("source").as<std::string>();
                require(read(path) == dirty_bytes &&
                            fs::path(path).parent_path() ==
                                private_cache / ".noveltea/build/working-text",
                        "Dirty source must reside in the isolated working cache.");
                pinned_source = path;
            }
            require(read(root / relative) == saved_bytes && !fs::exists(root / ".noveltea/build"),
                    "Working preparation must not publish to saved sources or build outputs.");
            std::map<std::string, std::string> pinned;
            const noveltea::cli::WorkingRuntimePhysicalInputs pinning{
                private_cache, overlays, deletions,
                [&](const std::string& path, const std::string& revision, std::string_view bytes) {
                    require(noveltea::authoring::source_revision_matches(bytes, revision),
                            "The pin callback must receive exactly admitted bytes.");
                    require(pinned.emplace(path, bytes).second,
                            "Ordinary source must be proved only once per artifact.");
                    return digest(std::string(bytes));
                }};
            const auto pinned_result = noveltea::cli::prepare_native_runtime_physical(
                prepared.at("artifact"), working_source, root.string(), {}, &pinning);
            require(noveltea::core::json_access::value_or(pinned_result, "status",
                                                          std::string("")) == "prepared" &&
                        pinned.at(relative) == dirty_bytes,
                    "One-pass working preparation must pin the dirty overlay bytes.");
            pinned.clear();
            overlays[relative] += "-- second edit\n";
            require(noveltea::core::json_access::value_or(
                        noveltea::cli::prepare_native_runtime_physical(
                            prepared.at("artifact"), working_source, root.string(), {}, &pinning),
                        "status", std::string("")) == "blocked",
                    "One-pass preparation must reject unproved dirty bytes.");
            require(noveltea::core::json_access::value_or(
                        noveltea::cli::prepare_native_runtime_physical(
                            prepared.at("artifact"), working_source, root.string(), {}, &working),
                        "status", std::string("")) == "blocked",
                    "Unproved dirty text must not be prepared.");
            working_source["sourceRevisions"][relative] =
                noveltea::authoring::exact_source_revision(overlays.at(relative));
            require(noveltea::core::json_access::value_or(
                        noveltea::cli::prepare_native_runtime_physical(
                            prepared.at("artifact"), working_source, root.string(), {}, &working),
                        "status", std::string("")) == "prepared" &&
                        read(pinned_source) == dirty_bytes,
                    "A later overlay must not replace previously prepared source bytes.");
            overlays.clear();
            deletions.insert(relative);
            working_source["sourceRevisions"][relative] = "absent";
            pinned.clear();
            require(noveltea::core::json_access::value_or(
                        noveltea::cli::prepare_native_runtime_physical(
                            prepared.at("artifact"), working_source, root.string(), {}, &pinning),
                        "status", std::string("")) == "blocked",
                    "One-pass preparation must reject an explicitly deleted source.");
            require(noveltea::core::json_access::value_or(
                        noveltea::cli::prepare_native_runtime_physical(
                            prepared.at("artifact"), working_source, root.string(), {}, &working),
                        "status", std::string("")) == "blocked",
                    "A working deletion must not fall back to the saved source.");
            require(noveltea::core::json_access::value_or(
                        noveltea::cli::prepare_native_runtime_physical(
                            prepared.at("artifact"), working_source, root.string(),
                            [] { return true; }, &working),
                        "status", std::string("")) == "cancelled",
                    "Cancelled working preparation must not publish.");
            fs::remove_all(private_cache);
        }
        prepared = noveltea::cli::prepare_native_runtime_physical(prepared.at("artifact"), source,
                                                                  root.string());
        require(noveltea::core::json_access::value_or(prepared, "status", std::string("")) ==
                    "prepared",
                "Small cache-publish fixture physical preparation failed.");
        certify_working_model_cache(root, fixture.parent_path() / "model-reference");
        write(root / "records/scenes/example.yaml", "id: example\n");
        write(root / "records/tests/example.yaml", "id: example\n");
        Json artifact = prepared.at("artifact");
        artifact["schema"] = "noveltea.prepared-runtime-artifact";
        if (!artifact.contains("sourceFingerprint") || !artifact["sourceFingerprint"].is_string())
            artifact["sourceFingerprint"] =
                "sha256:0000000000000000000000000000000000000000000000000000000000000000";
        Json catalog =
            Json::object({{"schema", "noveltea.runtime-test-catalog"}, {"entries", Json::array()}});
        auto& package_options = artifact["packageOptions"];
        const auto pin_entries = [&](Json& entries) {
            for (auto& entry : (entries).array_range()) {
                const auto bytes = read(entry.at("source").as<std::string>());
                entry["expectedSha256"] = "sha256:" + noveltea::core::sha256_hex(std::as_bytes(
                                                          std::span(bytes.data(), bytes.size())));
            }
        };
        pin_entries(artifact["fileEntries"]);
        pin_entries(package_options["fileEntries"]);
        std::set<std::string> runtime_path_names{"project.yaml"};
        for (const auto& entry : (artifact.at("fileEntries")).array_range()) {
            const auto source = std::filesystem::path(entry.at("source").as<std::string>());
            const auto relative = std::filesystem::relative(source, root).generic_string();
            if (!relative.starts_with(".noveltea/"))
                runtime_path_names.insert(relative);
        }
        for (const auto* name : {"records", "scripts", "i18n"}) {
            const auto folder = root / name;
            if (!std::filesystem::is_directory(folder))
                continue;
            for (const auto& file : std::filesystem::recursive_directory_iterator(folder)) {
                if (!file.is_regular_file())
                    continue;
                const auto path = std::filesystem::relative(file.path(), root).generic_string();
                if (path.starts_with("records/tests/"))
                    continue;
                const auto extension = file.path().extension();
                if ((std::string_view(name) == "records" &&
                     (extension == ".yaml" || extension == ".json" || extension == ".lua" ||
                      extension == ".rml" || extension == ".rcss")) ||
                    (std::string_view(name) == "scripts" && extension == ".lua") ||
                    (std::string_view(name) == "i18n" &&
                     (extension == ".yaml" || extension == ".json")))
                    runtime_path_names.insert(path);
            }
        }
        // Runtime packaging may legitimately filter assets after the Save
        // Contract was attached to the original unpartitioned compiler draft.
        // Test the compiler-owned projection against an independently
        // calculated UTF-16/FNV reference rather than recomputing the packaged
        // artifact's retained pre-export Save Contract.
        Json empty_compiled = Json::object(
            {{"bootstrapModule", jsoncons::json::object({{"kind", "script"}, {"id", "main"}})},
             {"archetypes", Json::array()},
             {"definitions", jsoncons::json::object({{"characters", Json::array()},
                                                     {"dialogues", Json::array()},
                                                     {"interactables", Json::array()},
                                                     {"interactions", Json::array()},
                                                     {"maps", Json::array()},
                                                     {"rooms", Json::array()},
                                                     {"scenes", Json::array()},
                                                     {"verbs", Json::array()}})},
             {"inventories", Json::array()},
             {"interactableInstances", Json::array()},
             {"properties", Json::array()},
             {"resources", jsoncons::json::object({{"assets", Json::array()},
                                                   {"animations", Json::array()},
                                                   {"layouts", Json::array()},
                                                   {"materialInterfaces", Json::array()},
                                                   {"scripts", Json::array()}})},
             {"traits", Json::array()}});
        require(noveltea::cli::compiled_project_save_contract(empty_compiled) ==
                    "sc2:6d78b64fe43492cdb2bbc17fe4782241",
                "Native Save Contract must match independently computed canonical hash.");
        auto drop_compiled = empty_compiled;
        drop_compiled["resources"]["assets"] = noveltea::core::json_access::parse(R"json([
            {"id":"coverage","kind":"image","path":"assets/coverage.png"},
            {"id":"depth","kind":"image","path":"assets/depth.png"},
            {"id":"unrelated","kind":"image","path":"assets/unrelated.png"}
        ])json")
                                                   .value();
        drop_compiled["stages"] = noveltea::core::json_access::parse(R"json([
            {"id":"drop-stage","nodes":[{"id":"parent","children":[
                {"id":"surface","dropSurface":{"kind":"canvas-region",
                    "mask":{"kind":"asset","id":"coverage"},
                    "depthMask":{"image":{"kind":"asset","id":"depth"}}}}
            ]}]}
        ])json")
                                      .value();
        Json revisions =
            Json::object({{"assets/coverage.png", "xxh3-128:11111111111111111111111111111111"},
                          {"assets/depth.png", "xxh3-128:22222222222222222222222222222222"},
                          {"assets/unrelated.png", "xxh3-128:33333333333333333333333333333333"}});
        const auto drop_contract =
            noveltea::cli::compiled_project_save_contract(drop_compiled, &revisions);
        auto changed_revisions = revisions;
        changed_revisions["assets/coverage.png"] = "xxh3-128:44444444444444444444444444444444";
        require(noveltea::cli::compiled_project_save_contract(drop_compiled, &changed_revisions) !=
                    drop_contract,
                "Coverage-mask-only change must invalidate the Save Contract.");
        changed_revisions = revisions;
        changed_revisions["assets/depth.png"] = "xxh3-128:44444444444444444444444444444444";
        require(noveltea::cli::compiled_project_save_contract(drop_compiled, &changed_revisions) !=
                    drop_contract,
                "Depth-mask-only change must invalidate the Save Contract.");
        changed_revisions = revisions;
        changed_revisions["assets/unrelated.png"] = "xxh3-128:44444444444444444444444444444444";
        require(noveltea::cli::compiled_project_save_contract(drop_compiled, &changed_revisions) ==
                    drop_contract,
                "An unrelated image-only change must not invalidate the Drop Save Contract.");
        // Actual physical raster evidence: 1x1 uncompressed RGBA TGA. The
        // opaque black region has zero coverage, but is a valid depth image.
        std::string raster(22, '\0');
        raster[2] = 2;   // true-color
        raster[12] = 1;  // width
        raster[14] = 1;  // height
        raster[16] = 32; // bits per pixel
        raster[17] = 8;  // alpha bits
        raster[21] = static_cast<char>(255);
        const auto mask_path = "assets/certify-drop-mask.tga";
        write(root / mask_path, raster);
        auto mask_project = noveltea::core::json_access::parse(R"json({
          "assets":{"mask":{"data":{"kind":"image","source":{"path":"assets/certify-drop-mask.tga"}}}},
          "stages":{"stage":{"data":{"nodes":[{"id":"surface","dropSurface":{
            "kind":"canvas-region","mask":{"$ref":{"collection":"assets","id":"mask"}}
          }}]}}}
        })json")
                                .value();
        std::map<std::string, std::string> mask_revisions{
            {mask_path, noveltea::authoring::exact_source_revision(raster)}};
        DropMaskInspectionCache mask_cache;
        require(
            native_project_drop_mask_diagnostics(mask_project, root, mask_revisions, &mask_cache)
                    .size() == 1,
            "Opaque black coverage must fail static inspection.");
        auto& drop_surface = mask_project["stages"]["stage"]["data"]["nodes"][0]["dropSurface"];
        drop_surface["depthMask"] = jsoncons::json::object({{"image", drop_surface.at("mask")}});
        drop_surface.erase("mask");
        require(
            native_project_drop_mask_diagnostics(mask_project, root, mask_revisions, &mask_cache)
                .empty(),
            "Uniform black depth must remain valid.");
        drop_surface["mask"] = Json(drop_surface.at("depthMask").at("image"));
        raster[18] = raster[19] = raster[20] = static_cast<char>(255);
        write(root / mask_path, raster);
        mask_revisions[mask_path] = noveltea::authoring::exact_source_revision(raster);
        require(
            native_project_drop_mask_diagnostics(mask_project, root, mask_revisions, &mask_cache)
                .empty(),
            "Changed positive coverage must invalidate the mask proof.");
        // Use the real compiler Save Contract and save decoder on the same
        // compiled gameplay definition with two different admitted mask rasters.
        auto mask_wire = compiled;
        mask_wire["resources"]["assets"].push_back(Json(Json::object({{"id", "certify-drop-mask"},
                                                                      {"kind", "image"},
                                                                      {"path", mask_path},
                                                                      {"aliases", Json::array()},
                                                                      {"sampling", "nearest"},
                                                                      {"width", 1},
                                                                      {"height", 1}})));
        mask_wire["stages"].push_back(noveltea::core::json_access::parse(R"json({
            "id":"certify-drop-stage","space":"canvas-2d","nodes":[
              {"id":"surface","dropSurface":{"kind":"canvas-region",
                "bounds":{"x":0,"y":0,"width":1,"height":1},
                "mask":{"kind":"asset","id":"certify-drop-mask"}}}
            ]})json")
                                          .value());
        auto pinned = source.at("sourceRevisions");
        pinned[mask_path] = mask_revisions.at(mask_path);
        mask_wire["saveContract"] =
            noveltea::cli::compiled_project_save_contract(mask_wire, &pinned);
        const auto first_project =
            noveltea::core::decode_compiled_project(mask_wire, "certify-drop-mask-before");
        require(static_cast<bool>(first_project), "Drop mask wire must admit before byte change.");
        const auto first_state = noveltea::core::SessionState::create(first_project.value());
        require(static_cast<bool>(first_state), "Could not create mask Save Contract session.");
        const auto first_save =
            noveltea::core::make_save_state(first_project.value(), first_state.value());
        require(static_cast<bool>(first_save), "Could not capture mask Save Contract save.");
        const auto old_save =
            noveltea::core::encode_save_state(first_project.value(), first_save.value());
        require(static_cast<bool>(old_save), "Could not encode mask Save Contract save.");
        raster[18] = raster[19] = raster[20] = static_cast<char>(128);
        write(root / mask_path, raster);
        pinned[mask_path] = noveltea::authoring::exact_source_revision(raster);
        mask_wire["saveContract"] =
            noveltea::cli::compiled_project_save_contract(mask_wire, &pinned);
        const auto second_project =
            noveltea::core::decode_compiled_project(mask_wire, "certify-drop-mask-after");
        require(static_cast<bool>(second_project), "Drop mask wire must admit after byte change.");
        require(first_project.value().save_contract() != second_project.value().save_contract(),
                "Mask-only source change must produce a different compiler-owned Save Contract.");
        require(!noveltea::core::decode_save_state(second_project.value(), old_save.value(),
                                                   "certify-drop-old-save"),
                "Save decoder must reject the previous mask-content contract.");
        std::filesystem::remove(root / mask_path);
        const auto retained =
            noveltea::cli::compiled_project_save_contract(artifact.at("compiledProject"));
        auto changed_presentation = artifact.at("compiledProject");
        changed_presentation["project"]["name"] = "Modified packaging title";
        changed_presentation["localization"] = Json::object();
        require(noveltea::cli::compiled_project_save_contract(changed_presentation) == retained,
                "Nonpersistent presentation metadata must not change Save Contract.");
        Json request =
            Json::object({{"projectRoot", root.string()},
                          {"compilerIdentity", "1.0.0:test-native-cache-publisher"},
                          {"artifact", artifact},
                          {"catalog", catalog},
                          {"runtimeInputPaths", runtime_path_names},
                          {"testInputPaths", Json::array({"records/tests/example.yaml"})},
                          {"authoringDiagnostics", Json::array()}});
        const auto snapshot = [&](const Json& paths) {
            Json revisions = Json::array();
            for (const auto& path : (paths).array_range()) {
                const auto metadata = invoke(
                    noveltea_tooling_path_metadata_json,
                    Json(Json::object({{"path", (root / path.as<std::string>()).string()}})));
                require(noveltea::core::json_access::value_or(metadata, "ok", false) &&
                            noveltea::core::json_access::value_or(metadata, "kind",
                                                                  std::string("")) == "file",
                        "Prepared source must have valid physical metadata.");
                revisions.push_back(jsoncons::json::object(
                    {{"path", path},
                     {"byteSize", metadata.at("byteSize")},
                     {"mtimeNanoseconds", metadata.at("mtimeNanoseconds")}}));
            }
            return revisions;
        };
        request["expectedRuntimeInputs"] = snapshot(request["runtimeInputPaths"]);
        request["expectedTestInputs"] = snapshot(request["testInputPaths"]);
        const auto publish = [&](const Json& input) {
            return invoke(noveltea_tooling_publish_runtime_cache_json, input);
        };
        const auto probe = [&]() {
            return invoke(
                noveltea_tooling_probe_runtime_cache_json,
                Json(Json::object({{"projectRoot", root.string()},
                                   {"compilerIdentity", request.at("compilerIdentity")}})));
        };
        require(probe().at("status") == "miss", "Clean fixture must miss cache.");
        auto invalid = request;
        invalid["artifact"]["compiledProject"]["project"] = Json::object();
        require(publish(invalid).at("published") == false, "Mismatched gameplay must fail.");
        invalid = request;
        invalid["runtimeInputPaths"] = Json::array({"project.yaml", "../escape"});
        require(publish(invalid).at("published") == false, "Escaping input must fail.");
        invalid = request;
        invalid["runtimeInputPaths"] = Json::array({"project.yaml"});
        require(publish(invalid).at("published") == false, "Missing discovered source must fail.");
        invalid = request;
        invalid.erase("expectedRuntimeInputs");
        require(publish(invalid).at("reason") == "publication-request-invalid",
                "Publisher must reject a revision-unpinned request.");
        // Regress the race where old artifact bytes were republished using
        // new metadata captured only after a source changed.
        const auto old_scene = read(root / "records/scenes/example.yaml");
        write(root / "records/scenes/example.yaml", "id: newer\n");
        const auto changed_scene_res = publish(request);
        if (noveltea::core::json_access::value_or(changed_scene_res, "reason", std::string("")) !=
            "prepared-inputs-changed")
            std::cerr << "Changed scene publish response: "
                      << noveltea::core::json_access::dump(changed_scene_res) << '\n';
        require(changed_scene_res.at("reason") == "prepared-inputs-changed",
                "Changed existing runtime source must reject stale artifact publication.");
        write(root / "records/scenes/example.yaml", old_scene);
        request["expectedRuntimeInputs"] = snapshot(request["runtimeInputPaths"]);
        const auto old_test = read(root / "records/tests/example.yaml");
        write(root / "records/tests/example.yaml", "id: newer-test\n");
        require(publish(request).at("reason") == "prepared-inputs-changed",
                "Changed Test source must reject stale catalog publication.");
        write(root / "records/tests/example.yaml", old_test);
        request["expectedTestInputs"] = snapshot(request["testInputPaths"]);
        require(probe().at("status") == "miss", "Failed publication must not install pointer.");
        const auto first_publish = publish(request);
        if (!noveltea::core::json_access::value_or(first_publish, "published", false))
            std::cerr << "Publisher response: " << noveltea::core::json_access::dump(first_publish)
                      << '\n';
        require(first_publish.at("published") == true, "Native cache publication must succeed.");
        const auto hit = probe();
        require(hit.at("status") == "hit" && hit.at("testCatalogStatus") == "hit",
                "Native reader must accept native-produced generation.");
        require(hit.at("artifact") == artifact && hit.at("catalog") == catalog,
                "Published data must match compiler-provided content.");
        if (!package_options.at("requiredShaderBinaryPaths").empty()) {
            const auto binary_name =
                package_options.at("requiredShaderBinaryPaths")[0].as<std::string>();
            const auto shader_path = root / ".noveltea/build" / binary_name;
            const auto original_binary = read(shader_path);
            write(shader_path, std::string(original_binary.size(), '\x5a'));
            require(probe().at("status") == "stale",
                    "A corrupted generated shader must invalidate the warm runtime cache.");
            require(publish(request).at("published") == false,
                    "Corrupted generated shaders must not be published in a new cache.");
            write(shader_path, original_binary);
            require(probe().at("status") == "hit",
                    "Restoring the pinned shader must restore the previous warm generation.");
        }
        const auto pointer = root / ".noveltea/cache/runtime/current";
        const auto old_pointer = read(pointer);
        invalid = request;
        invalid["cancelled"] = true;
        require(publish(invalid).at("reason") == "publication-cancelled",
                "Cancelled publication must be rejected without a pointer change.");
        require(read(pointer) == old_pointer,
                "Cancelled publication must preserve the complete incumbent generation.");
        invalid = request;
        invalid["expectedSourceGeneration"] = "not-the-current-native-generation";
        require(publish(invalid).at("reason") == "source-generation-changed",
                "Publisher must reject an invalid native source-generation proof.");
        require(read(pointer) == old_pointer,
                "Rejected native-generation proof must preserve the incumbent pointer.");
        write(root / "records/scenes/another.yaml", "id: another\n");
        require(publish(request).at("published") == false, "New source should block publication.");
        require(read(pointer) == old_pointer, "Failure must preserve existing pointer.");
        require(probe().at("status") == "stale", "New source must invalidate runtime.");
        std::filesystem::remove(root / "records/scenes/another.yaml");
        require(publish(request).at("published") == true, "Fresh generation should publish.");
        require(read(pointer) != old_pointer, "Republish must update generation pointer.");
        // Concurrent publishers must serialize their pointer revisions. No
        // caller may observe a half-written generation, or erase another
        // writer's installed generation directory during cleanup.
        std::vector<std::future<Json>> writers;
        for (int index = 0; index < 4; ++index)
            writers.push_back(std::async(std::launch::async, publish, request));
        for (auto& writer : writers)
            require(noveltea::core::json_access::value_or(writer.get(), "published", false),
                    "Concurrent identical source publications must succeed safely.");
        require(probe().at("status") == "hit" && probe().at("artifact") == artifact,
                "Concurrent publication must leave a complete, readable generation.");
        std::filesystem::remove(pointer);
        try {
            std::filesystem::create_symlink(root / "project.yaml", pointer);
        } catch (const std::filesystem::filesystem_error&) {
#if !defined(_WIN32)
            throw;
#endif
            // Windows CI may lack permission to create symlinks.
        }
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(pointer))) {
            require(publish(request).at("published") == false, "Symlink pointer must be refused.");
            require(read(root / "project.yaml") == baseline_project_yaml,
                    "Pointer must not overwrite symlink target.");
        }
        std::cout << "Native runtime-cache publication, drift, and rejection PASSED\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Native runtime-cache publication FAILED: " << error.what() << '\n';
        return 1;
    }
}
