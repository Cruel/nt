#pragma once
#include "native_authoring_shared.hpp"

#include <nlohmann/json.hpp>
#include <noveltea/core/feature_contract_graph.hpp>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>

namespace noveltea::cli {

[[nodiscard]] std::set<core::MaterialId>
custom_shadow_vertex_materials(const nlohmann::json& effective_materials);

struct NativeMessageProjection;
struct NativeMessageWorkflowEvidence;
[[nodiscard]] nlohmann::json lower_compiled_localization(const nlohmann::json& project,
                                                         const NativeMessageProjection& messages);

class NativeCompileDiagnostic : public std::runtime_error {
public:
    NativeCompileDiagnostic(std::string path, std::string code, std::string message);
    const std::string path;
    const std::string code;
};

using ControllerSourceReader = std::function<std::string(const std::string&)>;

// Physical Lua must be read against the same admitted source revision.
[[nodiscard]] std::string read_pinned_controller_source(const std::filesystem::path& root,
                                                        const std::string& relative,
                                                        const std::string& revision);
[[nodiscard]] ControllerSourceReader
pinned_controller_source_reader(const std::filesystem::path& root, const nlohmann::json& revisions);

void infer_stage_controller_resources(
    nlohmann::json& spatial, const nlohmann::json& scripts,
    const ControllerSourceReader& read_source = {},
    const nlohmann::json& input_actions = nlohmann::json::object());

// Attach pinned Asset-wide spawn metadata only for reachable Controller Model
// declarations. Keep Model-free and unrelated Asset records unchanged.
void lower_controller_model_catalogs(nlohmann::json& assets, const nlohmann::json& spatial,
                                     const ModelAttachmentLowerer& lower_model);

// Compiles a single already-admitted native Project generation. This does not
// read a warmed runtime artifact, mutate authoring data, or publish a cache.
// Callers must pin and recheck source authority around the compilation.
[[nodiscard]] nlohmann::json compile_native_compiled_project(
    const nlohmann::json& project, const nlohmann::json* source_revisions = nullptr,
    const ControllerSourceReader& read_source = {}, const ModelAttachmentLowerer& lower_model = {},
    const nlohmann::json* effective_materials = nullptr, core::Diagnostics* warnings = nullptr,
    const nlohmann::json* shader_compiler_result = nullptr,
    const std::function<void()>& checkpoint = {},
    NativeMessageWorkflowEvidence* message_workflow = nullptr);

} // namespace noveltea::cli
