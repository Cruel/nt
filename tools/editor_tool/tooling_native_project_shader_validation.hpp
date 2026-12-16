#pragma once

#include <jsoncons/json.hpp>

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
        jsoncons::json compiled;
        jsoncons::json reflections;
    };

    struct Work {
        std::size_t compiler_runs = 0;
        std::size_t reused_programs = 0;
        std::size_t output_proofs = 0;
        std::size_t interface_validations = 0;
        std::size_t interface_reuses = 0;
    };

    jsoncons::json validate(const std::filesystem::path& project_root,
                            const jsoncons::json& material_programs,
                            const std::map<std::string, std::string>& source_revisions, Work& work,
                            const WorkingShaderSources* working = nullptr,
                            const std::function<void()>& checkpoint = {},
                            const std::vector<std::string>* variants = nullptr);
    jsoncons::json reflected_materials(const jsoncons::json& compiled,
                                       const jsoncons::json& effective_materials, Work& work,
                                       const std::function<void()>& checkpoint = {});
    // Resident-only fast path. A persisted ledger never imports this evidence.
    std::optional<Stage> reuse_certified_stage(
        const std::filesystem::path& root, const jsoncons::json& material_programs,
        const jsoncons::json& effective_materials,
        const std::map<std::string, std::string>& source_revisions, bool working = false);
    void certify_stage(const std::filesystem::path& root, const jsoncons::json& material_programs,
                       const jsoncons::json& effective_materials,
                       const std::map<std::string, std::string>& source_revisions,
                       const Stage& stage, Work& work, bool working = false);
    jsoncons::json ledger() const;
    bool restore_ledger(const std::filesystem::path& root, const jsoncons::json& snapshot);
    void discard_certified_stage();
    void clear();

private:
    struct Entry {
        jsoncons::json response;
        std::map<std::string, std::string> source_revisions;
        std::map<std::filesystem::path, std::string> engine_revisions;
        bool failed = false;
    };
    struct ReflectionEntry {
        std::string identity;
        jsoncons::json diagnostics;
    };

    std::map<std::string, Entry> entries_;
    std::map<std::string, ReflectionEntry> reflection_entries_;
    struct ArtifactProof;
    struct CertifiedStage {
        jsoncons::json programs;
        jsoncons::json effective;
        std::map<std::string, std::string> dependencies;
        Stage result;
        bool working;
    };
    std::optional<CertifiedStage> certified_stage_;
    std::unique_ptr<ArtifactProof> artifact_proof_;
};

// One shared projection for both explicit shader commands and resident
// validation; the latter caches individual Material contributions.
jsoncons::json material_reflection_diagnostics(const jsoncons::json& compiled,
                                               const jsoncons::json& effective_materials);

// The saved runtime path uses the same semantic Model channel evidence as
// working validation. Preset-only Projects need no additional shader work.
// This is not physical artifact preparation or an export-profile projection.
class RuntimeSemanticShaderFailure : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
    [[nodiscard]] jsoncons::json diagnostics() const;
};

[[nodiscard]] jsoncons::json
compile_pinned_runtime_semantics(const jsoncons::json& project, const jsoncons::json& revisions,
                                 const jsoncons::json& effective_materials,
                                 const jsoncons::json& profile, const std::filesystem::path& root,
                                 const std::function<void()>& checkpoint = {});

} // namespace noveltea::tooling
