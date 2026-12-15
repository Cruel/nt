#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace noveltea::tooling {

struct WorkingShaderSources {
    std::map<std::string, std::string> overlays;
    std::set<std::string> deletions;
};

// Only the isolated working cache is eligible for reclamation.
void reclaim_working_shader_cache(const std::filesystem::path& root);

// Dependency-keyed shader preflight evidence. The Project owner must supply its
// independently verified source inventory, never a caller-provided revision.
// Restored evidence passes the same exact input/output proofs as resident hits.
class MaterialShaderValidationCache {
public:
    MaterialShaderValidationCache();
    ~MaterialShaderValidationCache();
    MaterialShaderValidationCache(MaterialShaderValidationCache&&) noexcept;
    MaterialShaderValidationCache& operator=(MaterialShaderValidationCache&&) noexcept;
    MaterialShaderValidationCache(const MaterialShaderValidationCache&) = delete;
    MaterialShaderValidationCache& operator=(const MaterialShaderValidationCache&) = delete;

    struct Stage {
        nlohmann::json compiled;
        nlohmann::json reflections;
    };

    struct Work {
        std::size_t compiler_runs = 0;
        std::size_t reused_programs = 0;
        std::size_t output_proofs = 0;
        std::size_t interface_validations = 0;
        std::size_t interface_reuses = 0;
    };

    nlohmann::json validate(const std::filesystem::path& project_root,
                            const nlohmann::json& material_programs,
                            const std::map<std::string, std::string>& source_revisions, Work& work,
                            const WorkingShaderSources* working = nullptr,
                            const std::function<void()>& checkpoint = {},
                            const std::vector<std::string>* variants = nullptr);
    nlohmann::json reflected_materials(const nlohmann::json& compiled,
                                       const nlohmann::json& effective_materials, Work& work,
                                       const std::function<void()>& checkpoint = {});
    // Resident-only fast path. A persisted ledger never imports this evidence.
    std::optional<Stage> reuse_certified_stage(
        const std::filesystem::path& root, const nlohmann::json& material_programs,
        const nlohmann::json& effective_materials,
        const std::map<std::string, std::string>& source_revisions, bool working = false);
    void certify_stage(const std::filesystem::path& root,
                       const nlohmann::json& material_programs,
                       const nlohmann::json& effective_materials,
                       const std::map<std::string, std::string>& source_revisions,
                       const Stage& stage, Work& work, bool working = false);
    nlohmann::json ledger() const;
    bool restore_ledger(const std::filesystem::path& root, const nlohmann::json& snapshot);
    void discard_certified_stage();
    void clear();

private:
    struct Entry {
        nlohmann::json response;
        std::map<std::string, std::string> source_revisions;
        std::map<std::filesystem::path, std::string> engine_revisions;
        bool failed = false;
    };
    struct ReflectionEntry {
        std::string identity;
        nlohmann::json diagnostics;
    };

    std::map<std::string, Entry> entries_;
    std::map<std::string, ReflectionEntry> reflection_entries_;
    struct ArtifactProof;
    struct CertifiedStage {
        nlohmann::json programs;
        nlohmann::json effective;
        std::map<std::string, std::string> dependencies;
        Stage result;
        bool working;
    };
    std::optional<CertifiedStage> certified_stage_;
    std::unique_ptr<ArtifactProof> artifact_proof_;
};

// One shared projection for both explicit shader commands and resident
// validation; the latter caches individual Material contributions.
nlohmann::json material_reflection_diagnostics(const nlohmann::json& compiled,
                                               const nlohmann::json& effective_materials);

// The saved runtime path uses the same semantic Model channel evidence as
// working validation. Preset-only Projects need no additional shader work.
// This is not physical artifact preparation or an export-profile projection.
class RuntimeSemanticShaderFailure : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
    [[nodiscard]] nlohmann::json diagnostics() const;
};

[[nodiscard]] nlohmann::json
compile_pinned_runtime_semantics(const nlohmann::json& project, const nlohmann::json& revisions,
                                 const nlohmann::json& effective_materials,
                                 const nlohmann::json& profile, const std::filesystem::path& root,
                                 const std::function<void()>& checkpoint = {});

} // namespace noveltea::tooling
