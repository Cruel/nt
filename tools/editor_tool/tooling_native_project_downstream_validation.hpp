#pragma once

#include "tooling_native.hpp"
#include "tooling_native_project_asset.hpp"
#include "tooling_native_project_localization.hpp"
#include "tooling_native_project_model.hpp"
#include "tooling_native_project_shader_validation.hpp"
#include "../project_authoring/validation_work_instrumentation.hpp"
#include "../project_authoring/native_authoring_messages.hpp"

#include <jsoncons/json.hpp>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::tooling {

using Json = jsoncons::json;
using SourceRevisions = std::map<std::string, std::string>;

// The admitting host owns source authority and projection preparation.
// This pipeline owns neither a ProjectSession nor a saved cache writer.
struct NativeDownstreamValidationSource {
    const std::filesystem::path& root;
    const SourceRevisions& exact_revisions;
    std::function<const SourceRevisions*()> revisions;
    std::function<bool()> watcher_proven;
    std::function<std::uint64_t()> watch_epoch;
    std::function<Json(Json&)> prepare_complete_project;
    std::function<Json(const Json&)> localization_source_view;
    std::function<Json(const Json&)> check_portable_sources;
    std::function<Json(const std::vector<std::string>&)> recheck_portable_sources;
    std::function<std::optional<std::string>(const std::string&)> material_effective;
    std::function<std::optional<Json>(const std::string&, const std::string&)>
        label_independent_record;
    std::function<std::optional<std::string>(const std::string&, const std::string&)>
        layout_comment_proof;
    const WorkingShaderSources* working_shaders = nullptr;
    const std::map<std::string, std::string>* working_overlays = nullptr;
    const std::set<std::string>* working_deletions = nullptr;
};

// Optional incremental reuse witnesses; absent proof defaults to recomputation.
struct DownstreamProjectionWork {
    std::size_t rechecked_records = 1;
    std::size_t rechecked_contributions = 1;
    std::size_t reference_indexed_records = 1;
    std::size_t localization_rebuilds = 1;
    std::size_t global_stage_executions = 1;
    std::size_t global_stage_reuses = 0;
};

struct NativeDownstreamValidationOptions {
    bool include_external_stages = true;
    bool full_validation = true;
    bool compiled_eligible = false;
    bool font_independent_source_change = false;
    bool readmitted = false;
    std::string_view saved_stage_ledger;
    DownstreamProjectionWork semantic_work;
    // The detached editor owner proved that only typed presentation transforms
    // or Asset labels differ from its previous admitted complete Project.
    bool working_font_inputs_unchanged = false;
    // Working-only semantic identity, assembled from changed native fragments
    // and admitted physical source identities, never a complete Project dump.
    const SourceRevisions* working_semantic_identity = nullptr;
    std::function<void()> checkpoint = {};
    // Only non-compact inspection/test callers need the expanded fontCoverageInputs JSON array.
    bool emit_font_coverage_inputs = false;
};

struct NativeDownstreamValidationCache {
    struct ExternalCheck {
        Json inputs;
        std::set<std::string> watched_paths;
        std::map<std::string, std::string> source_revisions;

        bool matches(const std::map<std::string, std::string>* current) const
        {
            if (!current)
                return false;
            for (const auto& [path, revision] : source_revisions) {
                const auto found = current->find(path);
                if (found == current->end() || found->second != revision)
                    return false;
            }
            return true;
        }

        bool matches_portable(const std::map<std::string, std::string>* current) const
        {
            if (!matches(current))
                return false;
            // Workflow files are independent of the Project YAML projection.
            // A prior portable proof must cover the *complete current* loose
            // workflow inventory, not merely whichever members existed when
            // its paths were captured.
            for (auto it = current->lower_bound("workflows/");
                 it != current->end() && it->first.starts_with("workflows/"); ++it)
                if (it->second != "absent" && !source_revisions.contains(it->first))
                    return false;
            return true;
        }

        // Only an unchanged portable input projection can use this path. A
        // changed physical source is rechecked individually before advancing
        // its proof; missing sources and new workflow members force the full
        // portable check and its attributable diagnostics.
        std::optional<std::vector<std::string>>
        portable_changed_paths(const std::map<std::string, std::string>* current) const
        {
            if (!current)
                return std::nullopt;
            std::vector<std::string> changed;
            for (const auto& [path, revision] : source_revisions) {
                const auto found = current->find(path);
                if (found == current->end() || found->second == "absent")
                    return std::nullopt;
                if (found->second != revision)
                    changed.push_back(path);
            }
            for (auto it = current->lower_bound("workflows/");
                 it != current->end() && it->first.starts_with("workflows/"); ++it)
                if (it->second != "absent" && !source_revisions.contains(it->first))
                    return std::nullopt;
            return changed;
        }
    };
    // Derived only from this session's last certified localization generation.
    // A new admission cannot borrow another Project's source projection.
    std::shared_ptr<const FontCoverageProjection> font_inputs;
    WorkingFontLocalizationCache working_font_localization_cache;
    std::map<std::string, std::string> stage_text_projection_sources;
    std::optional<Json> certified_font_result;
    std::uint64_t certified_system_font_generation = 0;
    std::shared_ptr<const FontCoverageProjection> certified_font_inputs;
    std::map<std::string, std::string> certified_font_sources;
    noveltea::tooling::FontCoverageSourceProofs font_source_proofs;
    noveltea::tooling::FontCoverageSourceProofs& current_font_proofs(std::uint64_t epoch)
    {
        if (font_source_proofs.watch_epoch != epoch) {
            font_source_proofs.project_fonts.clear();
            font_source_proofs.watch_epoch = epoch;
        }
        return font_source_proofs;
    }
    // Material resolution depends on the saved Material/Asset records and
    // source membership; shader contents are tracked separately by the
    // per-program compiler cache.
    std::optional<Json> material_records;
    std::optional<Json> material_assets;
    std::map<std::string, std::string> material_sources;
    // Canonical complete Project input, distinct from the independently
    // watched portable/notice/font/shader proofs. Text-only source changes
    // cannot change this YAML projection, but still recheck their own bytes.
    std::optional<Json> complete_project;
    std::map<std::string, std::string> complete_project_sources;
    // Exact authored generation behind the external input projections.
    // Independent of the complete Project object and compiler generation.
    SourceRevisions external_projection_sources;
    std::map<std::string, Json> external_projection_label_independent_records;
    DropMaskInspectionCache drop_mask_inspections;
    ModelInspectionCache model_inspections;
    std::optional<Json> model_inputs;
    SourceRevisions model_input_sources;
    std::map<std::string, std::string> complete_project_compiler_sources;
    // The result, not the complete compiled Project, crosses the CLI boundary.
    // Keep independent source evidence: restoring other stages cannot stamp
    // an unvalidated compiler result with a new generation.
    std::optional<Json> spatial_diagnostics;
    struct RetainedSemanticCompilation {
        SourceRevisions identity;
        SourceRevisions physical_sources;
        SourceRevisions shader_sources;
        Json material_inputs;
        Json shader_evidence;
        Json wire;
        cli::NativeMessageWorkflowEvidence message_workflow;
        Json diagnostics;
    };
    std::optional<RetainedSemanticCompilation> semantic_compilation;
    // Semantically compiled but not yet fully validated (e.g. a broken
    // physical Asset). This candidate cannot evict the last admitted wire.
    std::optional<RetainedSemanticCompilation> semantic_candidate;
    // Failed compilations still have exact diagnostic reuse evidence. Keep
    // that separately so an invalid edit does not evict the last good wire.
    SourceRevisions failed_semantic_identity;
    SourceRevisions failed_semantic_sources;
    Json failed_semantic_material_inputs;
    Json failed_semantic_shader_evidence;
    std::optional<Json> failed_semantic_diagnostics;
    // A retained successful result may outlive a failed candidate, but is
    // never current until this request proves compatibility again.
    bool semantic_compilation_current = false;
    std::optional<Json> spatial_mask_inputs;
    SourceRevisions spatial_mask_sources;
    std::map<std::string, std::string> spatial_sources;
    std::map<std::string, Json> spatial_label_independent_records;
    std::map<std::string, std::string> spatial_layout_text_proofs;
    Json material_programs = Json::object();
    Json material_effective = Json::object();
    noveltea::tooling::MaterialShaderValidationCache shader_cache;
    std::optional<ExternalCheck> portable_check;
    std::optional<ExternalCheck> notice_check;
    void clear_preparations(bool clear_shaders = true, bool clear_materials = true)
    {
        complete_project.reset();
        complete_project_sources.clear();
        external_projection_sources.clear();
        external_projection_label_independent_records.clear();
        drop_mask_inspections.clear();
        model_inspections.clear();
        model_inputs.reset();
        model_input_sources.clear();
        complete_project_compiler_sources.clear();
        spatial_diagnostics.reset();
        semantic_compilation.reset();
        semantic_candidate.reset();
        failed_semantic_identity.clear();
        failed_semantic_sources.clear();
        failed_semantic_material_inputs = Json::null();
        failed_semantic_shader_evidence = Json::null();
        failed_semantic_diagnostics.reset();
        semantic_compilation_current = false;
        spatial_mask_inputs.reset();
        spatial_mask_sources.clear();
        spatial_sources.clear();
        spatial_label_independent_records.clear();
        spatial_layout_text_proofs.clear();
        font_inputs.reset();
        working_font_localization_cache.clear();
        stage_text_projection_sources.clear();
        certified_font_result.reset();
        certified_system_font_generation = 0;
        certified_font_inputs.reset();
        certified_font_sources.clear();
        if (clear_materials) {
            material_records.reset();
            material_assets.reset();
            material_sources.clear();
            material_programs = Json::object();
            material_effective = Json::object();
        }
        portable_check.reset();
        notice_check.reset();
        if (clear_shaders)
            shader_cache.clear();
        else
            shader_cache.discard_certified_stage();
    }
};

SourceRevisions material_source_revisions(const SourceRevisions* revisions);
SourceRevisions complete_project_source_revisions(const SourceRevisions* revisions);
SourceRevisions compiled_semantic_source_revisions(const SourceRevisions* revisions);
SourceRevisions stage_text_projection_revisions(const SourceRevisions* revisions);

void trace_native_validation(const char* stage);
std::string serialize_stage_ledger(const NativeDownstreamValidationCache& state);
void restore_independent_stage_evidence(NativeDownstreamValidationCache& state,
                                        const std::filesystem::path& root,
                                        std::string_view serialized);
void hydrate_working_stage_evidence(NativeDownstreamValidationCache& state,
                                    const std::filesystem::path& root);

// Stage-local physical measurements are observational, not cache proofs.
class ScopedPhysicalValidationStage {
public:
    ScopedPhysicalValidationStage(noveltea::authoring::ValidationWorkCounters& counts, Json& stages,
                                  std::string_view name)
        : counts_(counts), stages_(stages), name_(name), started_(Clock::now()), before_(sample())
    {
    }
    ~ScopedPhysicalValidationStage() noexcept
    {
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
        try {
            const auto after = sample();
            stages_[name_] = Json::object(
                {{"fileByteReads", after[0] - before_[0]},
                 {"fileBytesRead", after[1] - before_[1]},
                 {"contentHashes", after[2] - before_[2]},
                 {"contentBytesHashed", after[3] - before_[3]},
                 {"parsedYaml", after[4] - before_[4]},
                 {"elapsedMicros",
                  std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started_)
                      .count()}});
        } catch (...) {
            // Work instrumentation cannot make validation fail.
        }
#endif
    }
    ScopedPhysicalValidationStage(const ScopedPhysicalValidationStage&) = delete;
    ScopedPhysicalValidationStage& operator=(const ScopedPhysicalValidationStage&) = delete;

private:
    using Clock = std::chrono::steady_clock;
    std::array<std::size_t, 5> sample() const noexcept
    {
        using noveltea::authoring::WorkCounter;
        return {
            counts_.get<WorkCounter::FileByteReads>(), counts_.get<WorkCounter::FileBytesRead>(),
            counts_.get<WorkCounter::ContentHashes>(),
            counts_.get<WorkCounter::ContentBytesHashed>(), counts_.get<WorkCounter::ParsedYaml>()};
    }
    noveltea::authoring::ValidationWorkCounters& counts_;
    Json& stages_;
    std::string name_;
    Clock::time_point started_;
    std::array<std::size_t, 5> before_;
};

// False indicates that the admitting host can no longer prove its source generation.
bool validate_native_downstream(NativeDownstreamValidationCache& state,
                                const NativeDownstreamValidationSource& source,
                                const NativeDownstreamValidationOptions& options, Json& result,
                                authoring::ValidationWorkCounters& work_counts,
                                Json& physical_stages);

} // namespace noveltea::tooling
