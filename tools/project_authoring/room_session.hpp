#pragma once

#include "contracts.hpp"
#include "localization_semantics.hpp"
#include "semantic_graph_dependencies.hpp"
#include "source_authority.hpp"
#include "source_analysis.hpp"
#include "working_generation_index.hpp"
#include "yaml_codec.hpp"
#include "yaml_transaction.hpp"

#include <cstdint>
#include <chrono>
#include <functional>
#include <filesystem>
#include <memory>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace noveltea::authoring {

struct SpeechSidecarSource;

struct RoomPatch {
    enum class Operation {
        Add,
        Replace,
        Remove
    } operation;
    std::string path;       // RFC 6901 within the Room record, never a filesystem path
    std::string value_json; // required for add/replace, absent for remove
    YamlCommentDisposition comments = YamlCommentDisposition::Keep;
    bool operator==(const RoomPatch&) const = default;
};

struct RoomSessionSnapshot {
    std::uint64_t working_revision = 0;
    std::string disk_source_revision;     // content identity of the admitted source
    std::string source_json;              // explicit working fields (not implicit defaults)
    std::string baseline_json;            // exact admitted saved semantic source values
    std::string normalized_json;          // only populated when native validation succeeds
    std::string normalized_baseline_json; // effective saved value, including for dirty records
    std::vector<RoomPatch> dirty_patches; // canonical native B->L diff for recovery replay
    bool dirty = false;
    bool valid = false;
    std::vector<Diagnostic> diagnostics;
    std::vector<std::string> conflicting_paths; // relative, unresolved local/external collisions
};

struct RoomSessionResult {
    bool accepted = false;
    std::string error;
    std::vector<std::string> affected_records;
    std::vector<Diagnostic> diagnostics_added;
    std::vector<Diagnostic> diagnostics_removed;
    RoomSessionSnapshot snapshot;
    std::vector<std::pair<std::string, std::string>> asset_trash_moves;
    struct CommentImpact {
        std::string file;
        std::string path;
        std::string comment;
        std::string kind;
    };
    std::vector<CommentImpact> comment_impacts;
};

struct ProjectAssetTransition {
    enum class Kind {
        Trash,
        Restore,
        Publish,
        Move,
        SourceFiles
    } kind = Kind::Trash;
    std::vector<std::string> paths;
    std::vector<std::pair<std::string, std::string>> moves;
    struct Publication {
        std::string project_relative_path;
        std::string staged_relative_path;
        std::string source_revision;
    };
    std::vector<Publication> publications;
    struct SourceFile {
        std::string path;
        std::string expected_revision;
        std::optional<std::string> contents;
    };
    std::vector<SourceFile> source_files;
};

enum class ProjectFileKind {
    TrackedSource,
    ProjectSource,
    IgnoredState,
    UntrackedFile
};
struct ProjectFile {
    std::string path; // canonical Project-relative, forward-slash identity
    ProjectFileKind kind;
};

// A parallel, single-Room certification slice of the future resident Project session.
// No editor, CLI, or runtime production path creates this session yet.
class RoomSession {
public:
    static std::unique_ptr<RoomSession> open(const std::filesystem::path& project_root,
                                             std::string room_id, std::string& error);
    static std::unique_ptr<RoomSession> open_map(const std::filesystem::path& project_root,
                                                 std::string map_id, std::string& error);
    static std::unique_ptr<RoomSession> open_record(const std::filesystem::path& project_root,
                                                    std::string family, std::string id,
                                                    std::string& error);
    // Stage a generic new record without touching disk. Physical creation is
    // owned by the same revision-checked transaction as normal scoped Save.
    static std::unique_ptr<RoomSession>
    stage_new_record(const std::filesystem::path& project_root, std::string family, std::string id,
                     std::string source_json, std::string& error,
                     std::map<std::string, std::string> layout_companions = {});
    // The same generic patch/save boundary with a different admitted source owner.
    // Kept parallel to the production workspace until the migration cutover.
    static std::unique_ptr<RoomSession>
    open_project_source(const std::filesystem::path& project_root, std::string& error,
                        bool validation_only = false, bool repairable_records = false);
    static std::unique_ptr<RoomSession>
    open_editor_source(const std::filesystem::path& project_root, std::string& error);
    static std::unique_ptr<RoomSession>
    open_traits_source(const std::filesystem::path& project_root, std::string& error);
    static std::unique_ptr<RoomSession>
    open_typography_source(const std::filesystem::path& project_root, std::string& error);
    static std::unique_ptr<RoomSession>
    stage_new_typography_source(const std::filesystem::path& project_root);
    static std::unique_ptr<RoomSession>
    open_localization_source(const std::filesystem::path& project_root,
                             std::string_view relative_path, std::string& error);
    // Reuse the same absent-fragment representation for new edits and recovery.
    static std::unique_ptr<RoomSession>
    stage_new_localization_source(const std::filesystem::path& project_root,
                                  std::string_view relative_path);
    static std::unique_ptr<RoomSession>
    open_speech_source(const std::filesystem::path& project_root, std::string audio_asset,
                       std::string& error);
    static std::unique_ptr<RoomSession>
    stage_new_speech_source(const std::filesystem::path& project_root, std::string audio_asset);

    RoomSessionSnapshot snapshot() const;
    RoomSessionResult patch(std::uint64_t expected_working_revision,
                            const std::vector<RoomPatch>& operations);
    // A scoped Save of this Room only. The expected disk identity must match the
    // admitted source; physical content is also compared exactly before replacement.
    RoomSessionResult save(std::string_view expected_disk_revision,
                           const std::vector<std::string>& invalid_source_paths = {});
    RoomSessionResult reconcile_disk();
    // The physical owner was verified absent. A dirty record becomes a
    // whole-owner conflict; a clean record is removed by ProjectSession.
    RoomSessionResult reconcile_deleted_disk();
    RoomSessionResult use_disk();
    RoomSessionResult use_disk_paths(const std::vector<std::string>& paths);
    std::unique_ptr<RoomSession> clone() const
    {
        return std::unique_ptr<RoomSession>(new RoomSession(*this));
    }
    const std::filesystem::path& source_path() const { return path_; }
    const std::vector<ProjectFile>& file_inventory() const { return file_inventory_; }

private:
    friend class ProjectSession;
    friend struct CleanCacheHydrator;
    RoomSession(std::filesystem::path path, std::string room_id, std::string source,
                std::string source_json);
    RoomSessionResult result(bool accepted, std::string error = {}, bool changed = false) const;
    const YamlSourceResult& working_yaml_source() const;
    bool has_working_source_changes() const;
    ValidationResult
    validate_source(std::string_view source_json,
                    const std::map<std::string, std::string>* layout_companions = nullptr) const;

    std::filesystem::path path_;
    std::string room_id_;
    std::string disk_source_;
    std::string disk_revision_;
    std::string disk_json_;
    std::string working_json_;
    std::vector<RoomPatch> unsaved_patches_;
    std::uint64_t working_revision_ = 0;
    bool is_project_ = false;
    bool is_editor_ = false;
    bool is_traits_ = false;
    bool is_typography_ = false;
    bool is_localization_ = false;
    bool is_speech_ = false; // strict JSON, unlike every other source
    bool is_map_ = false;
    std::string record_family_ = "rooms";
    std::string validation_contract_;
    // Bytes belonging to a staged Layout clone/rename. They do not exist at
    // the destination until the entire native Save journal is committed.
    std::map<std::string, std::string> layout_companion_sources_;
    std::string layout_companion_origin_;
    std::vector<std::string> conflicting_paths_;
    std::vector<ProjectFile> file_inventory_;
    // The exact projected YAML is independent of unrelated Project edits.
    // Include the patch decisions, not just the effective JSON: equal values
    // can deliberately retain/remove different authored comments.
    struct WorkingYamlCache {
        std::string disk_revision;
        std::string working_json;
        std::vector<RoomPatch> patches;
        YamlSourceResult result;
        mutable std::string source_revision;
    };
    mutable std::shared_ptr<const WorkingYamlCache> working_yaml_cache_;
    mutable std::optional<RoomSessionSnapshot> snapshot_cache_;
    // Companion contents and physical Asset membership are the external inputs
    // missing from a YAML-only snapshot revision. Never cache solely by YAML.
    mutable std::map<std::string, std::string> snapshot_layout_companions_;
    mutable std::map<std::string, bool> snapshot_asset_membership_;
    mutable std::optional<std::pair<std::string, ValidationResult>> asset_structural_cache_;
};

// Read only the compatible saved stage envelope; does not admit a semantic
// generation or acquire the saved validation writer lease.
std::optional<std::string> read_saved_validation_stage_ledger(const std::filesystem::path& root);

// Certification-only resident working model: manifest and touched Room/Map owners
// use one revision and one atomic generic patch batch. Production still uses TS.
class ProjectSession {
public:
    enum class SaveIntent {
        Journaled,
        ExplicitSingleFile
    };
    ~ProjectSession();
    static std::unique_ptr<ProjectSession> open(const std::filesystem::path& root,
                                                std::string& error);
    // The editor may admit a valid workspace identity with individually invalid
    // record files. CLI/runtime admission remains strict.
    static std::unique_ptr<ProjectSession> open_editor(const std::filesystem::path& root,
                                                       std::string& error);
    // Cold diagnostics may inspect malformed saved fragments, but cannot
    // expose such a Project as a mutable session.
    static std::optional<RoomSessionSnapshot>
    validate_cold_project(const std::filesystem::path& root, std::string& error);
    RoomSessionSnapshot snapshot() const;
    // Complete certification-only Project validation. Unlike snapshot(), this
    // includes every tracked record, not just editor-admitted working owners.
    // Validation owners and their physical proofs stay resident across calls.
    // Only for a caller that just established an authoritative physical
    // observation and will require a fresh post-validation observation.
    RoomSessionSnapshot validate_project(bool observed_at_entry = false,
                                         bool defer_publication_proof = false,
                                         bool retry_recovered_authority = true);
    // Electron's serialized worker can validate an unsaved working generation
    // against the resident physical observation. An intact watcher fence
    // replaces redundant scans; physical mutations still take the full path.
    RoomSessionSnapshot validate_working_project();
    // Isolate semantic work on a disposable, independently watched native
    // owner. Only the serialized authoring owner can adopt its derived caches.
    std::unique_ptr<ProjectSession> fork_working_validation();
    bool adopt_working_validation(ProjectSession& fork);
    // Native fragment generation for the replacement downstream transport.
    // Only the acknowledged generation may be the base; no saved publication.
    struct WorkingValidationGeneration {
        std::string metadata;
        std::string payload;
    };
    WorkingValidationGeneration
    working_validation_generation(std::uint64_t expected_revision,
                                  std::optional<std::string_view> acknowledged);
    std::vector<Diagnostic> locate_working_diagnostics(std::uint64_t expected_revision,
                                                       std::string_view projection_id,
                                                       std::vector<Diagnostic> diagnostics);
    // Portable exact-result cache shared by the opt-in editor worker and the
    // existing CLI Project owner; dirty working state is never published.
    struct CleanValidation {
        RoomSessionSnapshot snapshot;
        bool cache_hit = false;
        // A valid public validation can defer either clean-cache publication
        // (miss) or cache-hit acceptance until the independent post-preparation
        // generation proof. Standalone/editor cache hits verify immediately.
        std::optional<std::map<std::string, std::string>> deferred_exact_revisions;
        std::string deferred_resident_json;
        std::string stages_json;
        std::uint64_t validation_generation = 0;
    };
    // The native disk owner may have just observed the same source authority
    // before entering this serialized validation call.
    CleanValidation validate_clean_project(bool initially_observed = false,
                                           bool defer_valid_publication = false);
    // Accept only the same byte-exact path set as validation's pre-proof.
    // The caller must obtain post-proof evidence after complete preparation.
    bool publish_deferred_clean_validation(const CleanValidation& validated,
                                           const std::map<std::string, std::string>& post_revisions,
                                           std::string_view stages_json = "null",
                                           std::function<std::string()> deferred_stages = {});
    // Resident saved CLI hosts call this on their serialized idle loop.
    // A nonowner only attempts an OS lock at the five-second retry cadence.
    void enable_resident_cache_maintenance();
    // True only after the elected writer has fenced and settled its quiet-window
    // maintenance for the current saved generation.
    bool maintain_clean_cache(bool shutdown = false, bool already_observed = false);
    bool owns_clean_cache_lease() const noexcept;
    struct ValidationWork {
        std::size_t rechecked_records = 0;
        std::size_t retained_records = 0;
        std::size_t rechecked_contributions = 0;
        std::size_t retained_contributions = 0;
        std::size_t reference_indexed_records = 0;
        // Effective paths and typed reverse edges traversed for this
        // generation, including consumers skipped for non-overlapping paths.
        std::size_t typed_change_paths = 0;
        std::size_t typed_edges_considered = 0;
        std::size_t typed_consumer_invalidations = 0;
        std::size_t localization_rebuilds = 0;
        std::size_t global_stage_executions = 0;
        std::size_t global_stage_reuses = 0;
        std::size_t spatial_owner_evaluations = 0;
        std::size_t spatial_owner_reuses = 0;
        std::size_t diagnostic_assemblies = 0;
        std::size_t source_location_rebuilds = 0;
        // Profile-only explanations for conservative semantic work; these do
        // not change validation diagnostics or source authority.
        std::set<std::string> semantic_fallback_reasons;
        // Canonical record owners actually parsed / semantically rechecked.
        // An empty list with a new session admission must not be mistaken for
        // proof of incremental reuse by the public certification.
        std::set<std::string> rechecked_record_owners;
        std::set<std::string> rechecked_contribution_owners;
        std::set<std::string> invalidated_owners;
    };
    ValidationWork validation_work() const { return validation_work_; }
    // An internal consumer of the same serialized certification request may
    // reuse the resident semantic snapshot. The caller must subsequently
    // prove physical authority before publishing its derived result.
    std::optional<RoomSessionSnapshot> validated_snapshot_for_preparation() const
    {
        if (validation_pending_uncertain_ || !validation_pending_source_revisions_.empty() ||
            source_authority_->uncertain())
            return std::nullopt;
        return validation_snapshot_;
    }
    RoomSessionResult patch(std::uint64_t revision, const std::vector<RoomPatch>& patches,
                            const std::map<std::string, std::string>& disk_preconditions = {},
                            const std::map<std::string, std::string>& layout_copy_sources = {});
    RoomSessionResult inspect_record(std::string_view owner);
    RoomSessionResult reconcile_owner(std::string_view owner);
    // Restore one dirty checkpoint owner against its original semantic base,
    // then use the normal native three-way disk reconciler for offline edits.
    RoomSessionResult recover_owner(std::uint64_t revision, std::string_view owner,
                                    std::string_view old_disk_revision,
                                    std::string_view baseline_json, std::string_view working_json);
    RoomSessionResult use_disk(std::uint64_t revision, std::string_view owner,
                               const std::vector<std::string>& paths = {});
    RoomSessionResult use_disk_owners(std::uint64_t revision,
                                      const std::map<std::string, std::vector<std::string>>& paths);
    RoomSessionResult
    restore_conflicts(std::uint64_t revision,
                      const std::map<std::string, std::vector<std::string>>& conflicts);
    // Dirty shader text is a distinct source owner; the existing native shader
    // tool compiles it via an overlay root. Do not insert it into Material YAML.
    RoomSessionResult stage_shader_source(std::uint64_t revision, std::string_view relative_path,
                                          std::string source_text);
    // Unsaved Lua/RML/RCSS buffers are private to this editor-side session.
    // Source text is not inserted into YAML, and CLI sessions see only disk.
    RoomSessionResult stage_text_source(std::uint64_t revision, std::string_view relative_path,
                                        std::string source_text,
                                        std::string_view disk_precondition = {},
                                        bool recovering_deleted_source = false);
    // Exact-revision physical publication of previously admitted Lua/RML/RCSS
    // overlays. Uses the Project YAML transaction journal for crash recovery,
    // but writes verbatim text without interpreting it as YAML.
    RoomSessionResult
    save_text_sources(std::uint64_t revision, const std::vector<std::string>& paths,
                      const std::map<std::string, std::string>& disk_preconditions);
    const std::map<std::string, SourceAnalysis>& source_analyses() const;
    // Shared exact-text analysis for localization-only inline sources, including
    // Layout RML which is not part of the indexed Lua source inventory.
    const SourceAnalysis& localization_inline_analysis(std::string_view path,
                                                       std::string_view source) const;
    // A localization view's per-owner output is a pure projection of the
    // normalized record and the explicitly tracked cross-record dependencies.
    // Keep only the most recent projection per owner in this resident session.
    const std::string* cached_localization_record(std::string_view owner,
                                                  std::string_view normalized,
                                                  std::string_view dependencies) const;
    void store_localization_record(std::string owner, std::string normalized,
                                   std::string dependencies, std::string output) const;
    const std::set<std::string>*
    cached_localization_source_paths(std::string_view owner, std::string_view normalized) const;
    void store_localization_source_paths(std::string owner, std::string normalized,
                                         std::set<std::string> paths) const;
    std::uint64_t localization_record_cache_hits() const noexcept
    {
        return localization_record_cache_hits_;
    }
    std::uint64_t localization_source_path_cache_hits() const noexcept
    {
        return localization_source_path_cache_hits_;
    }
    std::pair<std::size_t, std::size_t> localization_structured_source_work() const noexcept
    {
        return {localization_structured_sources_.rechecked,
                localization_structured_sources_.reused};
    }
    const NativeStructuredSourcesCache& localization_source_work() const noexcept
    {
        return localization_structured_sources_;
    }
    const std::map<std::string, std::string>& text_source_overlays() const
    {
        return text_source_overlays_;
    }
    const std::map<std::string, std::string>& text_source_disk_revisions() const
    {
        return text_disk_revisions_;
    }
    struct WorkingPreparation {
        bool accepted = false;
        bool source_conflict = false;
        std::string error;
        std::uint64_t working_revision = 0;
        std::string project_json;
        std::string record_overrides_json;
        // Complete effective Project assembled by resident native validation,
        // rather than by overlaying dirty owners on a TypeScript saved Project.
        std::string complete_project_json;
        // Same admitted runtime-only Asset closure as the native CLI exporter.
        // Empty is meaningful; only complete preparation publishes the field.
        std::optional<std::set<std::string>> referenced_asset_ids;
        std::map<std::string, std::string> source_revisions;
        std::map<std::string, std::string> text_overlays;
        std::map<std::string, std::string> shader_overlays;
        std::vector<Diagnostic> diagnostics;
    };
    // Cached, assembled complete Project is owned by the serialized session.
    // Its jsoncons representation stays in preview_preparation.cpp so public
    // authoring headers do not need to include the heavyweight JSON DOM.
    struct CompleteProjectCache;
    // The editor's opt-in preparation seam: capture one revision-consistent
    // effective working Project, without persisting it or invoking the CLI.
    WorkingPreparation prepare_working(std::uint64_t expected_revision,
                                       std::string_view test_id = {},
                                       bool allow_invalid_test_semantics = false,
                                       bool reuse_validated_snapshot = false,
                                       bool editor_projection = false) const;
    std::uint64_t working_revision() const noexcept { return working_revision_; }
    // A caller that just completed clean validation may reuse its resident
    // snapshot. By default complete preparation checks physical sources again;
    // only a caller with its own mandatory post-preparation observation may
    // defer that intermediate check and must reject a changed generation.
    WorkingPreparation prepare_complete_working(std::uint64_t expected_revision,
                                                std::string_view test_id = {},
                                                bool reuse_clean_validation = false,
                                                bool defer_final_observation = false,
                                                bool editor_projection = false);
    std::pair<std::size_t, std::size_t> complete_project_assembly_work() const;
    std::size_t complete_project_snapshot_reads() const;
    // Read-only, revision-pinned semantic evidence from the resident native
    // Project. This deliberately does not require unrelated records to pass
    // semantic validation; incomplete owners are explicitly reported.
    // What timing of this Voice Cue must match to be current, as JSON, for the waveform editor.
    // `error` says why the cue cannot have timing.
    std::string speech_text(std::uint64_t expected_revision, const std::string& audio_asset,
                            const std::string& dialogue, const std::string& line,
                            const std::string& voice_cue, const std::string& text_locale);
    std::string semantic_graph(std::uint64_t expected_revision,
                               std::optional<std::uint64_t> known_generation = std::nullopt);
    struct GraphProof {
        std::optional<std::uint64_t> generation;
        bool complete = false;
        std::vector<std::string> incomplete_owners;
    };
    GraphProof semantic_graph_proof(std::uint64_t expected_revision);
    // Detached, scoped source projection for host focused preparation. Unlike
    // complete working admission, unrelated invalid owners are not a gate.
    // The host must re-prove this generation and exact physical revisions
    // before publishing a render derived from it.
    struct FocusedWorkingPreparation {
        bool accepted = false;
        std::string error;
        std::uint64_t working_revision = 0;
        std::optional<std::uint64_t> graph_generation;
        std::set<std::string> owners;
        std::string project_json;
        std::map<std::string, std::string> source_revisions;
        std::map<std::string, std::string> text_overlays;
        std::map<std::string, std::string> shader_overlays;
        std::string locale;
        // The authored identity remains the resource identity. Only its
        // selected physical realization changes for this detached snapshot.
        std::map<std::string, std::string> localized_assets;
        std::vector<Diagnostic> diagnostics;
        // Private normalized projection for the Room schema cutover. The
        // Stage catalogue contains exactly one Stage under its local ID;
        // the owning Room, not a standalone Stage record, proves admission.
        struct InlineStageOrigin {
            std::string room;
            std::string local;
        };
        std::optional<InlineStageOrigin> inline_stage_origin;
    };
    FocusedWorkingPreparation
    prepare_focused_working(std::uint64_t expected_revision, std::string_view subject,
                            std::string_view id, std::string_view locale = {},
                            const std::set<std::string>& input_owners = {},
                            bool interactive_editor = false, std::string_view sample_text = {},
                            std::string_view dialogue_line = {});
    RoomSessionResult publish_material_compiler_result(std::uint64_t revision,
                                                       std::string_view material_id,
                                                       std::string_view native_tool_result_json);
    std::optional<std::string> material_compiler_request(std::string_view material_id) const;
    // Effective inputs for the editor's inspected (possibly dirty) Material.
    std::optional<std::string> material_compiler_effective(std::string_view material_id) const
    {
        return resolved_material(material_id);
    }
    // The public disk validator must use the clean validation contributors,
    // not editor-inspected records_: those can be stale after saved edits or
    // carry unsaved overlays. Only call after successful clean validation.
    std::optional<std::string>
    validated_material_compiler_effective(std::string_view material_id) const;
    const std::map<std::string, std::string>& shader_source_overlays() const
    {
        return shader_overlays_;
    }
    RoomSessionResult
    save_owners(std::uint64_t revision, const std::vector<std::string>& owners, bool keep_mine,
                TransactionDecision comments,
                const std::map<std::string, std::vector<std::string>>& paths = {},
                const std::vector<std::string>& text_paths = {},
                const std::optional<ProjectAssetTransition>& assets = std::nullopt,
                SaveIntent intent = SaveIntent::Journaled);
    // Empty Project Explorer folders have no YAML or byte targets. Their
    // single-entry mkdir/rename/rmdir remains native-session-revision checked.
    RoomSessionResult mutate_source_directory(std::uint64_t revision, std::string_view kind,
                                              std::string_view source, std::string_view target);
    std::map<std::string, RoomSessionSnapshot> record_snapshots() const;
    // Read only named resident owners for operation-delta publication. Absence
    // is meaningful for deleted records and is not a disk lookup.
    std::optional<RoomSessionSnapshot> record_snapshot(std::string_view owner) const;
    // A pending deletion retains its exact saved source revision until Save.
    std::optional<std::string> deleted_record_revision(std::string_view owner) const;
    // Resolve editor logical Save units against the resident native working
    // records. Renderer tabs select units, but do not decide physical owners.
    std::map<std::string, std::vector<std::string>>
    resolve_save_units(const std::vector<std::string>& save_unit_ids) const;
    // Immutable disk-validation contributors, including lazily uninspected
    // record owners. Valid only after validate_project() has refreshed proof.
    std::map<std::string, RoomSessionSnapshot> validated_disk_record_snapshots() const;
    // Reconciliation can read disk contributors when stale localization alone
    // prevents a whole-Project validation proof.
    std::map<std::string, RoomSessionSnapshot> reconciliation_disk_record_snapshots() const;
    // Only for disk queries immediately following validated source admission.
    // Returns no evidence if the current revision is not the validated one.
    const ValidationResult* validated_disk_localization() const;
    RoomSessionResult save(std::string_view disk_revision)
    {
        for (const auto& [owner, record] : records_) {
            if (record->snapshot().dirty) {
                RoomSessionResult blocked;
                blocked.error = "Cannot partially save dirty native Project owner: " + owner;
                blocked.snapshot = snapshot();
                return blocked;
            }
        }
        if (source_authority_->uncertain()) {
            RoomSessionResult blocked;
            blocked.error = "Cannot save while Project source watcher authority is uncertain.";
            blocked.snapshot = snapshot();
            return blocked;
        }
        const auto prior_revision = source_->snapshot().disk_source_revision;
        const auto prior_working_json = source_->snapshot().source_json;
        auto result = source_->save(disk_revision, source_authority_->invalid_source_paths());
        if (result.accepted && result.snapshot.disk_source_revision != prior_revision &&
            !source_authority_->acknowledge_own_write("project.yaml",
                                                      result.snapshot.disk_source_revision))
            source_authority_->coverage_lost();
        if (result.accepted && source_->snapshot().source_json != prior_working_json)
            ++working_revision_;
        result.snapshot = snapshot();
        return result;
    }
    const std::vector<ProjectFile>& file_inventory() const { return source_->file_inventory(); }

    // Certified physical changes are separate from working-state mutation; #495
    // will reconcile these paths into the resident editor/daemon Project model.
    SourceObservation observe_sources();
    // The editor observer must receive changes even if validation or another
    // native operation was first to observe them.
    void enable_editor_source_observation() { editor_source_observation_ = true; }
    SourceObservation observe_editor_sources();
    bool fence_observed_sources() { return source_authority_->fence(); }
    bool source_watcher_proof_available() const noexcept
    {
        return source_authority_->watcher_proof_available();
    }
    std::optional<std::map<std::string, std::string>> verified_source_revisions() const
    {
        return source_authority_->verified_revisions();
    }
    const std::map<std::string, std::string>* verified_source_revisions_view() const noexcept
    {
        return source_authority_->verified_revisions_view();
    }
    std::uint64_t source_capture_count() const noexcept
    {
        return source_authority_->source_capture_count();
    }
    std::uint64_t source_watch_epoch() const noexcept { return source_authority_->watch_epoch(); }
    std::uint64_t source_revision_generation() const noexcept
    {
        return source_authority_->revision_generation();
    }
    // The observer's immutable, exactly hashed capture. Diagnostic projections
    // must consume these same bytes, not reopen files after observation.
    const VerifiedProjectSource* verified_observed_source(std::string_view path) const
    {
        return source_authority_->verified_source(path);
    }
    void source_watch_hint(std::string_view path) { source_authority_->hint(path); }
    void source_watch_coverage_lost()
    {
        exact_asset_proofs_.clear();
        source_authority_->coverage_lost();
    }

private:
    bool editor_source_observation_ = false;
    std::map<std::string, std::string> pending_editor_source_revisions_;
    struct ResidentSemanticGraph;
    std::optional<std::map<std::string, std::string>> working_validation_exact_revisions();
    struct WorkingValidationSources {
        std::uint64_t watch_epoch = 0;
        std::map<std::string, std::string> saved_revisions;
        std::map<std::string, std::string> revisions;
        // Views borrow native working buffers only during serialized capture;
        // no duplicate complete set of dirty source bytes is constructed.
        std::map<std::string, std::string_view> overlays;
        std::set<std::string> deletions;
    };
    WorkingValidationSources capture_working_validation_sources();
    void prove_working_validation_sources(std::uint64_t expected_revision,
                                          const WorkingValidationSources& sources);
    WorkingGenerationIndex working_generation_index_;
    void resolve_working_diagnostic_locations(std::vector<Diagnostic>& diagnostics,
                                              const std::map<std::string, std::string>& before,
                                              bool only_unlocated_working);
    struct WorkingValidationAdmission {
        std::uint64_t revision;
        std::map<std::string, std::string> saved_revisions;
        std::string projection_id;
        std::uint64_t watch_epoch;
    };
    std::optional<WorkingValidationAdmission> working_validation_admission_;
    std::shared_ptr<ResidentSemanticGraph> semantic_graph_;
    void invalidate_semantic_graph();
    void ensure_semantic_graph(std::uint64_t expected_revision);
    void advance_semantic_graph_after_inspect(const std::string& owner);
    void advance_semantic_graph_after_patch(const std::set<std::string>& affected);
    bool advance_semantic_graph_records(const std::set<std::string>& affected, bool external);
    bool advance_semantic_graph_owners(const std::set<std::string>& affected, bool external);
    bool advance_semantic_graph_external(const std::set<std::string>& reconciled = {});
    void advance_semantic_graph_after_text(const std::string& path);
    void rebuild_semantic_graph(std::uint64_t expected_revision);
    struct CacheLease;
    void initialize_cache_lease();
    void note_disk_cache_change();
    bool acquire_cache_lease_if_due();
    static std::unique_ptr<ProjectSession> open_impl(const std::filesystem::path& root,
                                                     std::string& error, bool validation_only,
                                                     bool repairable_records = false);
    bool repairable_raw_record(std::string_view relative_path) const;
    ProjectSession(std::unique_ptr<RoomSession> source,
                   std::unique_ptr<SourceAuthority> source_authority, std::filesystem::path root,
                   std::string traits_baseline_json);
    std::optional<std::string> resolved_material(std::string_view material_id) const;
    void index_text_owner(std::string_view owner, std::string_view raw_json);
    std::map<std::string, std::string> staged_layout_text_sources() const;
    void reindex_asset_consumers(std::string_view asset_id);
    ValidationResult validate_working_localization() const;
    void append_text_source_diagnostics(RoomSessionSnapshot& state) const;
    // Every Speech Sidecar with its working content, sorted by Audio Asset.
    std::vector<SpeechSidecarSource> speech_sidecar_sources() const;
    // Fingerprint of a recording by Project path, or empty when the file is missing.
    std::string speech_recording_fingerprint(const std::string& path) const;
    void append_speech_diagnostics(
        RoomSessionSnapshot& state,
        const std::function<std::optional<std::string>(std::string_view, std::string_view)>&
            resolve) const;
    RoomSessionSnapshot snapshot_with_dirty_count(std::size_t* dirty_count) const;
    std::unique_ptr<RoomSession> source_;
    std::unique_ptr<SourceAuthority> source_authority_;
    // Immutable parsed source values shared by admission, observation and
    // validation within this Project session; never a source freshness proof.
    std::shared_ptr<YamlDecodeCache> yaml_decode_cache_;
    std::filesystem::path root_;
    std::unique_ptr<CacheLease> cache_lease_;
    bool clean_cache_write_allowed_ = true;
    bool resident_cache_maintenance_ = false;
    bool cache_maintenance_pending_ = true;
    bool cache_maintenance_active_ = false;
    bool cache_maintenance_shutdown_ = false;
    bool cache_maintenance_published_ = false;
    std::chrono::steady_clock::time_point cache_quiet_until_{};
    std::chrono::steady_clock::time_point cache_next_lease_attempt_{};
    std::chrono::steady_clock::time_point cache_next_maintenance_attempt_{};
    std::optional<std::map<std::string, std::string>> cache_stage_revisions_;
    // Resident-only exact binary proofs. A physical revision is reusable only
    // while a healthy watcher (including inode watches for hard links) fences
    // the source; never admit this map from a persisted cache.
    std::map<std::string, std::pair<std::string, std::string>> exact_asset_proofs_;
    // Content fingerprints of recordings with timing, keyed by path and physical revision.
    mutable std::map<std::string, std::pair<std::string, std::string>> speech_recordings_;
    std::string cache_stage_json_;
    // The elected writer invokes this only at actual publication/shutdown,
    // after the same physical generation proof as the semantic snapshot.
    std::function<std::string()> cache_stage_builder_;
    std::string traits_baseline_json_;
    std::map<std::string, std::unique_ptr<RoomSession>> records_;
    // Persisted records removed from the working Project retain their exact
    // physical baselines until an atomic structural Save commits the deletion.
    std::map<std::string, std::unique_ptr<RoomSession>> deleted_records_;
    std::map<std::string, std::unique_ptr<RoomSession>> validation_records_;
    std::map<std::string, std::string> validation_source_revisions_;
    // Source changes observed outside validation remain pending until the next
    // diagnostic generation consumes their exact physical evidence.
    std::map<std::string, std::string> validation_pending_source_revisions_;
    // Binary Asset changes invalidate their owners even if the YAML revision
    // stays constant. Carry the evidence across separate watcher polls.
    std::set<std::string> validation_pending_asset_owners_;
    bool validation_pending_uncertain_ = false;
    std::map<std::string, std::string> validation_shader_overlays_;
    std::map<std::string, std::string> validation_text_source_overlays_;
    std::map<std::string, Diagnostic> validation_source_errors_;
    std::set<std::string> validation_source_paths_;
    std::optional<RoomSessionSnapshot> validation_snapshot_;
    // Increases only when a new verified disk-validation contributor generation
    // is published; repeated preparation of the same generation is unchanged.
    std::uint64_t validation_generation_ = 0;
    // Cold diagnostics stay usable without materializing record sessions or graph contents.
    friend struct CleanCacheHydrator;
    void hydrate_clean_validation();
    void revoke_clean_validation();
    std::optional<RoomSessionSnapshot> try_hydrate_working_from_clean_cache();
    std::function<bool()> pending_clean_hydration_;
    std::string pending_clean_resident_json_;
    std::string pending_clean_cache_file_revision_;
    std::string pending_clean_cache_stage_revision_;
    mutable ValidationWork validation_work_;
    mutable bool validation_view_active_ = false;
    struct ValidationContribution {
        bool valid = false;
        bool dirty = false;
        std::vector<Diagnostic> diagnostics;
    };
    mutable std::map<std::string, ValidationContribution> validation_contributions_;
    // The post-record diagnostic stages depend on semantic content, not
    // presentation-only record metadata. Retain their raw diagnostics so the
    // current generation can reattach source coordinates after a YAML edit.
    struct GlobalValidationContribution {
        bool input_valid = false;
        bool output_valid = false;
        std::vector<Diagnostic> diagnostics;
    };
    mutable std::optional<GlobalValidationContribution> validation_global_contribution_;
    mutable bool reuse_validation_global_contribution_ = false;
    // Source locations belong to the exact saved YAML revision. Unaffected
    // owners never need to be parsed again just to locate diagnostics.
    struct SourceLocationContribution {
        std::string revision;
        std::vector<YamlSourceLocation> locations;
    };
    std::map<std::string, SourceLocationContribution> validation_source_locations_;
    // Normalized records and their reverse reference edges are reused across
    // validation generations, and invalidated by exact normalized content.
    struct IndexedNormalizedRecord {
        std::string normalized_json;
        std::vector<SemanticGraphDependency> dependencies;
    };
    std::map<std::string, IndexedNormalizedRecord> validation_normalized_records_;
    std::map<std::string, std::map<std::string, std::vector<std::string>>>
        validation_reference_consumers_;
    std::set<std::string> validation_invalidated_owners_;
    // Complete Project assembly is a separate consumer of validation. Retain
    // invalidations until it has incorporated them, even if a graph query or
    // another validation request consumes the current validation generation.
    std::set<std::string> complete_project_pending_owners_;
    std::map<std::string, ValidationResult> validation_spatial_contributions_;
    std::string validation_spatial_cursor_settings_;
    std::map<std::string, std::string> shader_overlays_;
    std::map<std::string, std::string> text_source_overlays_;
    // Baseline at the first unsaved text edit. Source observation may advance
    // the *current* disk revision, but must never rebase an overlay silently.
    std::map<std::string, std::string> text_overlay_disk_revisions_;
    std::map<std::string, std::string> inline_text_sources_;
    std::map<std::string, std::string> inline_source_diagnostic_paths_;
    std::set<std::string> text_source_paths_;
    std::map<std::string, std::string> text_disk_revisions_;
    std::map<std::string, std::set<std::string>> text_source_owners_;
    std::map<std::string, std::set<std::string>> asset_text_consumers_;
    // Last indexed semantic source per owner. Reindexing an unchanged owner
    // must not revoke a validated localization generation.
    std::map<std::string, std::string> indexed_text_sources_;
    // Exact graph inputs owned by each indexed record: physical path membership
    // and inline text bytes. Graph publication compares only the touched owner.
    std::map<std::string, std::map<std::string, std::string>> graph_text_owner_inputs_;
    // Graph-specific changes survive validation consuming its own pending set.
    std::set<std::string> graph_pending_text_paths_;
    std::map<std::string, std::string> graph_pending_source_revisions_;
    std::set<std::string> graph_pending_asset_owners_;
    // Referenced Asset normalization is reusable while its exact on-disk YAML
    // revision remains unchanged. A working Asset always takes precedence.
    struct IndexedAsset {
        std::string revision;
        std::optional<std::string> normalized;
    };
    std::map<std::string, IndexedAsset> indexed_asset_sources_;
    std::map<std::string, std::set<std::string>> layout_declared_scripts_;
    mutable std::map<std::string, SourceAnalysis> text_analysis_cache_;
    mutable std::map<std::string, SourceAnalysis> localization_inline_analysis_cache_;
    struct LocalizationRecordCache {
        std::string normalized;
        std::string dependencies;
        std::string output;
    };
    mutable std::map<std::string, LocalizationRecordCache> localization_record_cache_;
    mutable std::uint64_t localization_record_cache_hits_ = 0;
    struct LocalizationSourcePathsCache {
        std::string normalized;
        std::set<std::string> paths;
    };
    mutable std::map<std::string, LocalizationSourcePathsCache> localization_source_paths_cache_;
    mutable std::uint64_t localization_source_path_cache_hits_ = 0;
    std::shared_ptr<CompleteProjectCache> complete_project_cache_;
    std::map<std::string, ValidationResult> material_compiler_results_;
    // Previous Patch publication may serve as the next command's diagnostic
    // baseline only while native source authority still proves its generation.
    // Inspections and compiler results can change the editor view without a
    // working-revision increment and explicitly discard this shortcut.
    std::optional<RoomSessionSnapshot> patch_published_snapshot_;
    std::size_t patch_published_dirty_count_ = 0;
    std::uint64_t patch_published_source_generation_ = 0;
    std::uint64_t patch_published_watch_epoch_ = 0;
    std::uint64_t working_revision_ = 0;
    // Full cross-record resolver analysis is immutable between Project edit
    // generations and inspected-owner inventory changes.
    mutable std::optional<ValidationResult> interaction_resolver_cache_;
    mutable std::uint64_t interaction_resolver_revision_ = 0;
    mutable std::size_t interaction_resolver_owner_count_ = 0;
    mutable std::optional<std::vector<std::pair<std::string, std::string>>> interaction_sources_;
    mutable std::optional<std::vector<std::pair<std::string, std::string>>> test_sources_;
    mutable std::vector<std::pair<std::string, std::string>> interaction_resolver_sources_;
    // Reuse unchanged localization fragments across unrelated Project snapshots;
    // only native i18n edits and observed i18n source changes invalidate them.
    mutable std::optional<ValidationResult> localization_cache_;
    // The semantic owner already knows when its effective localization
    // contribution is rebuilt. Synchronization must not rehash its text
    // merely to recognize an unchanged generation.
    mutable std::uint64_t localization_content_generation_ = 0;
    std::optional<std::uint64_t> generation_localization_indexed_;
    WorkingGenerationIndex::Identities generation_localization_identities_;
    std::set<std::string> generation_localization_containers_;
    mutable NativeStructuredSourcesCache localization_structured_sources_;
    // An effective lock materialized from sparse disk content is still a
    // working-session invariant, even before the policy YAML is next saved.
    std::optional<std::string> localization_source_lock_;
};

} // namespace noveltea::authoring
