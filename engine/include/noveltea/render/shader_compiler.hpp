#pragma once
#ifndef NOVELTEA_RENDER_SHADER_COMPILER_HPP
#define NOVELTEA_RENDER_SHADER_COMPILER_HPP

#include "noveltea/render/material.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace noveltea {

enum class ShaderCompileSeverity {
    Info,
    Warning,
    Error,
};

enum class ShaderCompileDiagnosticCode {
    InvalidVariant,
    InvalidSourcePath,
    UnsafeIncludePath,
    MissingShaderc,
    MissingBgfxInclude,
    MissingSource,
    MissingVaryingDefinition,
    SourceReadFailed,
    SourceWriteFailed,
    CompilerFailed,
    ContractViolation,
    ReflectionFailed,
    CacheReadFailed,
    CacheWriteFailed,
};

struct ShaderCompileVariant {
    std::string name;
    std::string platform;
    std::string profile;
};

struct ShaderCompileDiagnostic {
    ShaderCompileSeverity severity = ShaderCompileSeverity::Error;
    ShaderCompileDiagnosticCode code = ShaderCompileDiagnosticCode::CompilerFailed;
    ShaderId shader;
    ShaderStage stage = ShaderStage::Fragment;
    std::string variant;
    std::filesystem::path source_path;
    std::filesystem::path output_path;
    std::string command_line;
    int exit_code = 0;
    std::string message;
    std::optional<std::size_t> line;
};

struct ShaderCompileOptions {
    std::filesystem::path project_root;
    std::filesystem::path engine_shader_root;
    std::filesystem::path output_root;
    std::filesystem::path cache_root;
    std::vector<ShaderCompileVariant> variants;
    bool force_rebuild = false;
    std::map<std::string, std::string> source_overlays;
    std::set<std::string> deleted_sources;
    // Internal parallel worker manifest shard: when set, workers read the
    // shared manifest.json read-only and write only their updates here so the
    // coordinator merges manifest.json once atomically.
    std::filesystem::path manifest_shard_path;
};

struct ShaderSourceProgramRequest {
    std::string vertex_source;
    std::string fragment_source;
    std::string varying_definition;
    std::string interface_contract;
    std::string interface_fingerprint;
    MaterialShaderOutput shader_output = MaterialShaderOutput::Sdr;
    // The Material declares a Curve or Gradient, so its role's s_paramLut stage is reserved.
    bool parameter_lut = false;
};

enum class ShaderReflectedInputKind {
    Uniform,
    SampledImage,
};

struct ShaderReflectedInput {
    std::string name;
    ShaderReflectedInputKind kind = ShaderReflectedInputKind::Uniform;
    std::string type;
    std::uint16_t array_size = 1;
    std::uint16_t register_index = 0;
    std::uint16_t register_count = 0;
};

struct ShaderSourceDependencyRevision {
    std::string identity;
    std::string content_hash;
};

struct ShaderSourceCompileOutput {
    ShaderStage stage = ShaderStage::Fragment;
    std::string variant;
    std::string source_identity;
    std::vector<std::string> dependencies;
    std::vector<ShaderSourceDependencyRevision> dependency_revisions;
    std::filesystem::path output_path;
    std::string runtime_path;
    std::string cache_key;
    std::string byte_hash;
    std::uint64_t byte_size = 0;
    std::vector<ShaderReflectedInput> reflected_inputs;
    std::optional<std::string> browser_payload;
    bool cache_hit = false;
};

struct ShaderSourceProgramCompileResult {
    std::string program_identity;
    std::vector<ShaderSourceCompileOutput> outputs;
    std::vector<ShaderCompileDiagnostic> diagnostics;

    [[nodiscard]] bool has_errors() const noexcept;
    [[nodiscard]] bool success() const noexcept { return !has_errors(); }
};

struct ShaderCompileOutput {
    ShaderId shader;
    ShaderStage stage = ShaderStage::Fragment;
    std::string variant;
    std::filesystem::path source_path;
    std::filesystem::path output_path;
    std::string runtime_path;
    std::string cache_key;
    std::string byte_hash;
    std::uint64_t byte_size = 0;
    bool cache_hit = false;
};

struct ShaderCompileResult {
    ShaderMaterialProject project;
    std::vector<ShaderCompileOutput> outputs;
    std::vector<ShaderCompileDiagnostic> diagnostics;

    [[nodiscard]] bool has_errors() const noexcept;
    [[nodiscard]] bool success() const noexcept { return !has_errors(); }
};

[[nodiscard]] std::optional<ShaderCompileVariant>
shader_compile_variant_from_name(std::string_view name);

[[nodiscard]] std::vector<ShaderCompileVariant>
shader_compile_variants_from_names(const std::vector<std::string>& names,
                                   std::vector<ShaderCompileDiagnostic>* diagnostics = nullptr);

class ShaderCompilerService {
public:
    [[nodiscard]] ShaderSourceProgramCompileResult
    compile_source_program(const ShaderSourceProgramRequest& request,
                           const ShaderCompileOptions& options) const;

    [[nodiscard]] ShaderCompileResult
    compile_shader_project(const ShaderMaterialProject& project,
                           const ShaderCompileOptions& options) const;

    [[nodiscard]] static bool
    materialize_embedded_resources(const std::filesystem::path& cache_root);

    [[nodiscard]] static bool
    merge_manifest_shards(const std::filesystem::path& cache_root,
                          const std::vector<std::filesystem::path>& shards);
};

[[nodiscard]] std::string_view to_string(ShaderCompileSeverity severity) noexcept;
[[nodiscard]] std::string_view to_string(ShaderCompileDiagnosticCode code) noexcept;

} // namespace noveltea

#endif // NOVELTEA_RENDER_SHADER_COMPILER_HPP
