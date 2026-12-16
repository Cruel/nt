#include "tooling_native_c.h"
#include <noveltea/core/json_access.hpp>
#include "tooling_native.hpp"
#include "tooling_native_project_asset.hpp"
#include "tooling_native_project_bundle.hpp"
#include "tooling_native_project_localization.hpp"
#include "tooling_native_project_sync.hpp"
#include "tooling_native_project_downstream_validation.hpp"

#include "../project_authoring/room_session.hpp"
#include "../project_authoring/diagnostic_location_index.hpp"
#include "../project_authoring/validation_work_instrumentation.hpp"

#include <jsoncons/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <cctype>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;
using noveltea::authoring::DiagnosticLocationIndex;
using noveltea::authoring::DiagnosticLocationPolicy;
using noveltea::authoring::ProjectSession;
using noveltea::authoring::YamlSourceResult;

using noveltea::tooling::complete_project_source_revisions;
using noveltea::tooling::material_source_revisions;
using noveltea::tooling::ScopedPhysicalValidationStage;
using noveltea::tooling::stage_text_projection_revisions;
using noveltea::tooling::trace_native_validation;

// The compiled validation result does not include Layout source bytes. For
// plain Layout companions, a complete trailing comment line can change the
// physical generation without changing compiler diagnostics. Keep this proof
// deliberately narrower than general Lua/RML/RCSS semantic equivalence:
// managed Messages may depend on source snapshots and tracking anchors.
std::optional<std::string> layout_comment_independent_revision(const ProjectSession& session,
                                                               std::string_view path,
                                                               std::string_view revision)
{
    constexpr std::string_view prefix = "records/layouts/";
    if (!path.starts_with(prefix))
        return std::nullopt;
    const auto rest = path.substr(prefix.size());
    const auto slash = rest.find('/');
    if (slash == std::string_view::npos || slash == 0)
        return std::nullopt;
    const auto leaf = rest.substr(slash + 1);
    if (leaf != "layout.lua" && leaf != "layout.rml" && leaf != "layout.rcss")
        return std::nullopt;
    const auto* observed = session.verified_observed_source(path);
    if (!observed || observed->revision != revision)
        return std::nullopt;
    const auto clean = [&](std::string_view source) {
        const auto analysis = noveltea::authoring::analyze_project_text(path, source);
        return analysis.complete && analysis.diagnostics.empty() && analysis.messages.empty();
    };
    const std::string_view bytes = observed->bytes;
    if (!clean(bytes))
        return std::nullopt;
    auto body = bytes;
    // Strip only standalone, single-line trailing comments and whitespace.
    // Never remove a long-bracket Lua comment opener or an unterminated block.
    const auto trim_end = [](std::string_view value) {
        const auto last = value.find_last_not_of(" \t\r\n");
        return last == std::string_view::npos ? std::string_view{} : value.substr(0, last + 1);
    };
    body = trim_end(body);
    while (!body.empty()) {
        const auto newline = body.find_last_of("\r\n");
        const auto start = newline == std::string_view::npos ? 0 : newline + 1;
        auto line = body.substr(start);
        const auto first = line.find_first_not_of(" \t");
        if (first == std::string_view::npos)
            break;
        line.remove_prefix(first);
        const bool comment =
            leaf == "layout.lua" ? line.starts_with("--") && !line.substr(2).starts_with("[")
            : leaf == "layout.rml"
                ? line.starts_with("<!--") && line.find("-->", 4) == line.size() - 3
                : line.starts_with("/*") && line.find("*/", 2) == line.size() - 2;
        if (!comment)
            break;
        body = trim_end(body.substr(0, start));
    }
    if (body != bytes) {
        // The compiler serializes the text as JSON. Do not hide malformed
        // encoding or control bytes in an otherwise ignored comment.
        const auto suffix = bytes.substr(body.size());
        if (!std::ranges::all_of(suffix,
                                 [](unsigned char c) {
                                     return (c >= 32 && c <= 126) || c == '\t' || c == '\r' ||
                                            c == '\n';
                                 }) ||
            !clean(body))
            return std::nullopt;
    }
    return noveltea::authoring::exact_source_revision(body);
}

// The disk owner retains source authority and publication lifecycle.
struct OwnerValidation {
    std::mutex mutex;
    std::filesystem::path root;
    std::unique_ptr<ProjectSession> session;
    std::string pending_generation;
    std::map<std::string, std::string> pending_exact_revisions;
    std::uint64_t session_admissions = 0;
    // Retain coordinates only for the last exact admitted generation. The
    // resident source authority already owns the immutable decoded YAML.
    std::string location_generation;
    std::map<std::string, Json, std::less<>> diagnostic_locations;
    noveltea::tooling::NativeDownstreamValidationCache stages;
};

OwnerValidation*& resident_slot()
{
    static OwnerValidation* owner = nullptr;
    return owner;
}

OwnerValidation& resident()
{
    static OwnerValidation value;
    resident_slot() = &value;
    return value;
}

bool fence_resident_sources(ProjectSession& session, bool invalid_result = false)
{
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::SourceGenerationFences>();
    // The native authority supplies a synchronous inotify/USN/FSEvents fence
    // when its coverage is reliable. Unsupported or inaccessible host monitors
    // must re-prove the entire source inventory by exact observation instead.
    if (session.source_watcher_proof_available())
        return session.fence_observed_sources();
    const auto observation = session.observe_sources();
    if (observation.full_rescan || !observation.scoped_authority ||
        !observation.delta.added.empty() || !observation.delta.changed.empty() ||
        !observation.delta.removed.empty())
        return false;
    if (observation.authoritative)
        return observation.unchanged;
    // A malformed YAML record is still an exact, physically observed source.
    // An invalid Project's public diagnostics can be returned when a second
    // capture proves the same bytes and membership. No successful Project,
    // compiler result, or clean ledger can be published from this path.
    // Reject unsafe references instead of treating escaped targets as stable
    // attributable YAML errors.
    return invalid_result && !observation.invalid_sources.empty() &&
           std::none_of(observation.invalid_sources.begin(), observation.invalid_sources.end(),
                        [](const auto& source) {
                            return source.error.find("not contained in the Project") !=
                                   std::string::npos;
                        });
}

Json work_counts_json(const noveltea::authoring::ValidationWorkCounters& counts)
{
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
    Json result = Json::object();
    for (const auto& [field, value] : counts.fields())
        result[std::string(field)] = value;
    return result;
#else
    (void)counts;
    return Json::object();
#endif
}

Json response_for(const noveltea::authoring::RoomSessionSnapshot& snapshot, bool warm,
                  const ProjectSession::ValidationWork& work, bool cli_only = false)
{
    Json diagnostics = Json::array();
    Json cli_diagnostics = Json::array();
    for (const auto& diagnostic : snapshot.diagnostics) {
        if (!cli_only) {
            Json value = Json::object({{"code", diagnostic.code},
                                       {"path", diagnostic.path},
                                       {"severity", diagnostic.severity},
                                       {"message", diagnostic.message},
                                       {"sourcePath", diagnostic.source_path}});
            if (diagnostic.line)
                value["line"] = *diagnostic.line;
            if (diagnostic.column)
                value["column"] = *diagnostic.column;
            diagnostics.push_back(std::move(value));
        }

        // CLI validate has a narrower presentation policy than local
        // editor-native diagnostics. Conditional selectors are an authoring
        // explanation rather than a CLI validation finding. Preserve them in
        // diagnostics above but not in the separate CLI oracle projection.
        if (diagnostic.code == "authoring.interaction.selector-conditional")
            continue;
        const bool invalid_manifest_yaml =
            diagnostic.code == "source.project" && diagnostic.source_path == "project.yaml" &&
            diagnostic.message.starts_with("Invalid Project manifest YAML:");
        // The editor-native graph retains its precise diagnostic identity and
        // semantic owner pointer. The public CLI's disk-admission contract
        // instead reports an unparseable physical record source as a workspace
        // read failure at its actual tracked YAML path.
        const bool invalid_record_yaml =
            diagnostic.code == "source.yaml" && diagnostic.source_path.starts_with("records/");
        Json projected = Json::object({{"code", invalid_manifest_yaml ? "WORKSPACE_MANIFEST_INVALID"
                                                : invalid_record_yaml ? "WORKSPACE_SOURCE_READ"
                                                                      : diagnostic.code},
                                       {"severity", diagnostic.severity},
                                       {"path", invalid_manifest_yaml ? "/project.yaml"
                                                : invalid_record_yaml ? "/" + diagnostic.source_path
                                                                      : diagnostic.path},
                                       {"message", diagnostic.message}});
        if (!diagnostic.source_path.empty())
            projected["sourceUrl"] = "project:/" + diagnostic.source_path;
        if (diagnostic.line)
            projected["line"] = *diagnostic.line;
        if (diagnostic.column)
            projected["column"] = *diagnostic.column;
        // The compiler stage reports the same Hotspot no-target information
        // under its existing AUTHORING_* diagnostic identity as well.
        if (diagnostic.code == "hotspot.authoring.target.none") {
            auto compiler = projected;
            compiler["code"] = "AUTHORING_HOTSPOT_AUTHORING_TARGET_NONE";
            cli_diagnostics.push_back(std::move(compiler));
        }
        cli_diagnostics.push_back(std::move(projected));
    }
    Json result = Json::object(
        {{"ok", true},
         {"valid", snapshot.valid},
         {"semanticValid", snapshot.valid},
         {"compiledEligible", false},
         {"exitCode", snapshot.valid ? 0 : 1},
         {"warm", warm},
         {"cliDiagnostics", std::move(cli_diagnostics)},
         {"work", Json::object({{"recheckedRecords", work.rechecked_records},
                                {"retainedRecords", work.retained_records},
                                {"recheckedContributions", work.rechecked_contributions},
                                {"retainedContributions", work.retained_contributions},
                                {"referenceIndexedRecords", work.reference_indexed_records},
                                {"localizationRebuilds", work.localization_rebuilds},
                                {"globalStageExecutions", work.global_stage_executions},
                                {"globalStageReuses", work.global_stage_reuses},
                                {"spatialOwnerEvaluations", work.spatial_owner_evaluations},
                                {"spatialOwnerReuses", work.spatial_owner_reuses},
                                {"diagnosticAssemblies", work.diagnostic_assemblies},
                                {"sourceLocationRebuilds", work.source_location_rebuilds},
                                {"semanticFallbackReasons", work.semantic_fallback_reasons},
                                {"coldValidationFallback", false},
                                {"recheckedRecordOwners", work.rechecked_record_owners},
                                {"recheckedContributionOwners", work.rechecked_contribution_owners},
                                {"invalidatedOwners", work.invalidated_owners}})}});
    if (!cli_only)
        result["diagnostics"] = std::move(diagnostics);
    return result;
}

bool final_source_generation_matches(OwnerValidation& state, const std::filesystem::path& root,
                                     std::string_view expected)
{
    if (!state.session || state.pending_generation.empty() || state.pending_generation != expected)
        return false;
    const auto unchanged = [&]() {
        noveltea::authoring::count_validation_work<
            noveltea::authoring::WorkCounter::DiskSafetyChecks>();
        noveltea::authoring::ScopedValidationStageTime<
            noveltea::authoring::WorkCounter::DiskSafetyMicros>
            timed;
        return json_access::value_or(native_project_disk_safety(root), "ok", false) &&
               fence_resident_sources(*state.session);
    };
    try {
        // A final, independent proof after all semantic/external stages. The
        // earlier preparation proof alone cannot certify public publication.
        return unchanged() && [&] {
            noveltea::authoring::ScopedValidationStageTime<
                noveltea::authoring::WorkCounter::SourceGenerationMicros>
                timed;
            return native_project_source_generation(*state.session, root, true,
                                                    "validation-final-generation", nullptr,
#if defined(__APPLE__)
                                                    nullptr) ==
#else
                                                    &state.pending_exact_revisions) ==
#endif
                   expected;
        }() && unchanged();
    } catch (const std::exception&) {
        return false;
    }
}

Json validate(std::string_view request_text)
{
    const auto request = json_access::parse(request_text).value();
    if (!request.is_object() || !request.contains("projectRoot") ||
        !request["projectRoot"].is_string() || request["projectRoot"].as<std::string>().empty())
        return Json::object(
            {{"ok", false}, {"error", "Native disk validation requires projectRoot."}});
    const auto root_utf8 = request["projectRoot"].as<std::string>();
    const auto requested = std::filesystem::path(std::u8string(root_utf8.begin(), root_utf8.end()));
    if (!requested.is_absolute())
        return Json::object(
            {{"ok", false}, {"error", "Native disk validation requires an absolute root."}});
    const auto root = std::filesystem::canonical(requested);
    noveltea::authoring::ValidationWorkCounters work_counts;
    noveltea::authoring::ScopedValidationWork work_scope(work_counts);
    Json physical_stages = Json::object();
    auto& state = resident();
    std::scoped_lock lock(state.mutex);
    if (json_access::value_or(request, "action", std::string("validate")) == "release") {
        if (state.root == root) {
            state.session.reset();
            state.stages.clear_preparations();
            state.root.clear();
            state.pending_generation.clear();
            state.location_generation.clear();
            state.diagnostic_locations.clear();
        }
        return Json::object({{"ok", true}});
    }
    if (json_access::value_or(request, "action", std::string("validate")) == "maintenance") {
        // The daemon owner calls this only while idle. The elected cache
        // writer uses its own resident SourceAuthority; a nonowner performs
        // only the five-second nonblocking OS lock retry.
        if (state.root != root) {
            state.session.reset();
            state.stages.clear_preparations();
            state.root = root;
            state.location_generation.clear();
            state.diagnostic_locations.clear();
        }
        if (!state.session) {
            std::string error;
            state.session = ProjectSession::open(root, error);
            if (!state.session)
                return Json::object({{"ok", false}, {"error", error}});
            ++state.session_admissions;
            state.session->enable_resident_cache_maintenance();
        }
        const bool ready = state.session->maintain_clean_cache();
        return Json::object(
            {{"ok", true}, {"writer", state.session->owns_clean_cache_lease()}, {"ready", ready}});
    }
    if (json_access::value_or(request, "action", std::string("validate")) ==
        "diagnostic-locations") {
        if (!request.contains("expectedSourceGeneration") ||
            !request.at("expectedSourceGeneration").is_string() || !request.contains("paths") ||
            !request.at("paths").is_array())
            return Json::object(
                {{"ok", false},
                 {"error", "Native diagnostic locations require a source generation and paths."}});
        const auto expected = request.at("expectedSourceGeneration").as<std::string>();
        const auto conflict = [&]() -> Json {
            state.session.reset();
            state.stages.clear_preparations(false, false);
            state.pending_generation.clear();
            state.pending_exact_revisions.clear();
            state.location_generation.clear();
            state.diagnostic_locations.clear();
            return Json::object(
                {{"ok", false},
                 {"kind", "conflict"},
                 {"error", "Project sources changed during diagnostic source lookup."}});
        };
        if (state.root != root || !final_source_generation_matches(state, root, expected))
            return conflict();
        if (state.location_generation != expected) {
            state.location_generation = expected;
            state.diagnostic_locations.clear();
        }
        auto& resolved = state.diagnostic_locations;
        std::map<std::string, DiagnosticLocationIndex, std::less<>> sources;
        std::size_t reused = 0;
        const auto present = [&](const std::string& relative) {
            const auto revision = state.pending_exact_revisions.find(relative);
            return revision != state.pending_exact_revisions.end() && revision->second != "absent";
        };
        Json located = Json::array();
        for (const auto& item : request.at("paths").array_range()) {
            if (!item.is_string())
                return Json::object(
                    {{"ok", false},
                     {"error", "Native diagnostic location path must be a string."}});
            const auto pointer = item.as<std::string>();
            if (const auto cached = resolved.find(pointer); cached != resolved.end()) {
                ++reused;
                located.push_back(cached->second);
                continue;
            }
            std::string relative = "project.yaml";
            std::string local = pointer;
            if (!pointer.empty() && pointer.front() == '/') {
                const auto first_end = pointer.find('/', 1);
                const auto family = pointer.substr(1, first_end - 1);
                if (family == "editor") {
                    relative = "editor.yaml";
                    local = first_end == std::string::npos ? "" : pointer.substr(first_end);
                } else if (family == "traits") {
                    relative = "traits.yaml";
                    local = first_end == std::string::npos ? "" : pointer.substr(first_end);
                } else if (family == "typography") {
                    relative = "typography.yaml";
                    local = first_end == std::string::npos ? "" : pointer.substr(first_end);
                } else if (family == "localization") {
                    relative = "i18n/project.yaml";
                    local = first_end == std::string::npos ? "" : pointer.substr(first_end);
                    if (local.starts_with("/messages/") ||
                        local.starts_with("/structuredMessageIds/")) {
                        relative = "i18n/messages.yaml";
                    } else if (local.starts_with("/translations/")) {
                        const auto begin = sizeof("/translations/") - 1;
                        const auto end = local.find('/', begin);
                        const auto locale = local.substr(begin, end - begin);
                        static const std::regex safe_locale(R"([A-Za-z0-9]+(-[A-Za-z0-9]+)*)");
                        if (std::regex_match(locale, safe_locale)) {
                            relative = "i18n/locales/" + locale + ".yaml";
                            local = end == std::string::npos ? "" : local.substr(end);
                        }
                    }
                } else if (first_end != std::string::npos) {
                    const auto id_end = pointer.find('/', first_end + 1);
                    const auto id = pointer.substr(first_end + 1, id_end - first_end - 1);
                    // Source identities are derived from known Project record
                    // paths, never arbitrary relative locations from callers.
                    if (!family.empty() && !id.empty() &&
                        std::all_of(family.begin(), family.end(),
                                    [](unsigned char c) { return std::isalnum(c) || c == '-'; }) &&
                        std::all_of(id.begin(), id.end(), [](unsigned char c) {
                            return std::isalnum(c) || c == '-' || c == '_';
                        })) {
                        const auto candidate = "records/" + family + "/" + id + ".yaml";
                        if (present(candidate)) {
                            relative = candidate;
                            local = id_end == std::string::npos ? "" : pointer.substr(id_end);
                        }
                    }
                }
            }
            Json position = Json::object({{"sourceUrl", "project:/" + relative}});
            auto indexed = sources.find(relative);
            if (indexed == sources.end()) {
                // SourceAuthority decoded these bytes during the exact source
                // observation. Never open another Project or reread its YAML.
                const auto* observed = state.session->verified_observed_source(relative);
                const auto revision = state.pending_exact_revisions.find(relative);
                const auto available = observed && observed->yaml &&
                                       revision != state.pending_exact_revisions.end() &&
                                       observed->revision == revision->second &&
                                       observed->bytes.size() < 8 * 1024 * 1024;
                indexed =
                    sources
                        .try_emplace(relative, available ? *observed->yaml : YamlSourceResult{},
                                     DiagnosticLocationPolicy::Saved)
                        .first;
            }
            if (const auto coordinates = indexed->second.resolve(local)) {
                position["line"] = coordinates->line;
                position["column"] = coordinates->column;
            }
            if (!position.contains("line")) {
                position["line"] = 1;
                position["column"] = 1;
            }
            resolved.emplace(pointer, position);
            located.push_back(std::move(position));
        }
        if (!final_source_generation_matches(state, root, expected))
            return conflict();
        Json result = Json::object({{"ok", true}, {"locations", std::move(located)}});
        if (json_access::value_or(request, "profileWork", false))
            result["work"] = Json::object({{"sources", sources.size()},
                                           {"sourceReads", 0},
                                           {"yamlDecodes", 0},
                                           {"reusedPaths", reused}});
        return result;
    }
    if (json_access::value_or(request, "action", std::string("validate")) ==
        "source-generation-proof") {
        const auto conflict = [&]() -> Json {
            // Observation must not consume inventory changes that the next validation
            // would otherwise use to revoke its admitted Project.
            state.session.reset();
            // A newly added/removed shader source requires fresh Project
            // admission, not recompilation of unrelated resident programs.
            // The next proven inventory revokes affected compiler entries.
            state.stages.clear_preparations(false, false);
            state.pending_generation.clear();
            return Json::object(
                {{"ok", false}, {"kind", "conflict"}, {"error", "Project sources changed."}});
        };
        if (state.root != root || !state.session || !request.contains("expectedSourceGeneration") ||
            !request.at("expectedSourceGeneration").is_string() ||
            state.pending_generation.empty() ||
            request.at("expectedSourceGeneration").as<std::string>() != state.pending_generation)
            return conflict();
        if (!final_source_generation_matches(
                state, root, request.at("expectedSourceGeneration").as<std::string>())) {
            noveltea::authoring::trace_source_proof_event("validation-final", "conflict");
            return conflict();
        }
        return Json::object({{"ok", true},
                             {"sessionAdmissions", state.session_admissions},
                             {"work", work_counts_json(work_counts)}});
    }
    if (json_access::value_or(request, "action", std::string("validate")) != "validate")
        return Json::object({{"ok", false}, {"error", "Unknown disk-validation action."}});
    state.pending_generation.clear();
    state.pending_exact_revisions.clear();
    if (state.root != root) {
        state.session.reset();
        state.stages.clear_preparations();
        state.root = root;
        state.location_generation.clear();
        state.diagnostic_locations.clear();
    }
    auto captures_before = state.session ? state.session->source_capture_count() : 0;
    auto record_hits_before = state.session ? state.session->localization_record_cache_hits() : 0;
    auto source_hits_before =
        state.session ? state.session->localization_source_path_cache_hits() : 0;
    std::string readmission_reason;
    bool font_independent_source_change = false;
    if (state.session) {
        const auto observed = state.session->observe_sources();
        const auto shader_file = [](const std::string& path) {
            return path.starts_with("shaders/");
        };
        // Shader code and opaque audio/video Asset bytes cannot affect a localization Message
        // or a selected font face. Retain only the independent font stage;
        // portable Asset checks and exact publication proofs still execute.
        const auto font_independent_file = [&](const std::string& path) {
            if (shader_file(path))
                return true;
            if (!path.starts_with("assets/"))
                return false;
            return path.ends_with(".mp3") || path.ends_with(".ogg") || path.ends_with(".wav") ||
                   path.ends_with(".flac") || path.ends_with(".opus") || path.ends_with(".mp4") ||
                   path.ends_with(".webm");
        };
        font_independent_source_change =
            !observed.delta.changed.empty() && observed.delta.added.empty() &&
            observed.delta.removed.empty() &&
            std::all_of(observed.delta.changed.begin(), observed.delta.changed.end(),
                        font_independent_file) &&
            std::all_of(observed.watch_paths.begin(), observed.watch_paths.end(),
                        font_independent_file);
        const bool unsafe_external_source = std::any_of(
            observed.invalid_sources.begin(), observed.invalid_sources.end(),
            [](const auto& source) {
                return source.error.find("not contained in the Project") != std::string::npos;
            });
        // A proven membership delta is owned by the existing ProjectSession:
        // its pending source revisions retire removed contributors while the
        // old reverse edges remain available for impact calculation. A scoped
        // observation of an invalid source is also sufficient to preserve the
        // other resident owners and their attributable diagnostics.
        if (observed.full_rescan || (!observed.authoritative && !observed.scoped_authority) ||
            unsafe_external_source) {
            readmission_reason = observed.full_rescan     ? "source-authority-recovery"
                                 : unsafe_external_source ? "unsafe-external-source"
                                                          : "source-authority-unproven";
            state.session.reset();
            state.stages.clear_preparations(false, false);
            // The replacement authority starts its scan count at zero.
            captures_before = 0;
            record_hits_before = 0;
            source_hits_before = 0;
        } else {
            // Portable packaging includes loose watched source families even
            // when they have no YAML owner. A newly added workflow, for
            // example, was never in the previous stage's watched_paths and
            // cannot be detected by comparing only retained source revisions.
            // Record inventory changes in source-bearing collections can also
            // change portable/notice inputs on deletion without parsing any
            // surviving owner. Room/Map and localization membership alone do
            // not revoke otherwise independent external stages.
            const auto source_bearing_membership = [](const std::string& path) {
                if (path.starts_with("i18n/"))
                    return false;
                if (!path.starts_with("records/"))
                    return true;
                return path.starts_with("records/assets/") ||
                       path.starts_with("records/animations/") ||
                       path.starts_with("records/layouts/") ||
                       path.starts_with("records/materials/") ||
                       path.starts_with("records/scripts/");
            };
            const auto membership_changed = [&](const auto& paths) {
                return std::any_of(paths.begin(), paths.end(), source_bearing_membership);
            };
            // A source inventory change or Project/YAML source edit may alter
            // the complete Project even if the downstream semantic stage
            // reuses its contribution. A text-only Lua/RML/RCSS edit may not.
            const auto project_input_source = [](std::string_view path) {
                return path.starts_with("i18n/") || path.ends_with(".yaml") ||
                       path.ends_with(".yml");
            };
            const auto changes_project_input = [&](const auto& paths) {
                return std::any_of(paths.begin(), paths.end(), project_input_source);
            };
            if (!observed.delta.added.empty() || !observed.delta.removed.empty() ||
                changes_project_input(observed.delta.changed) ||
                changes_project_input(observed.watch_paths))
                state.stages.complete_project.reset();
            if (membership_changed(observed.delta.added) ||
                membership_changed(observed.delta.removed))
                state.stages.portable_check.reset();
            const auto asset_record = [](const std::string& path) {
                return path.starts_with("records/assets/") && path.ends_with(".yaml");
            };
            if (std::any_of(observed.delta.added.begin(), observed.delta.added.end(),
                            asset_record) ||
                std::any_of(observed.delta.removed.begin(), observed.delta.removed.end(),
                            asset_record))
                state.stages.notice_check.reset();
            const auto revoke = [&](auto& cached) {
                if (!cached)
                    return;
                const auto changed = [&](std::string_view path) {
                    for (const auto& source : cached->watched_paths)
                        if (source == path || source.starts_with(std::string(path) + "/"))
                            return true;
                    return false;
                };
                for (const auto& path : observed.delta.changed)
                    if (changed(path)) {
                        cached.reset();
                        return;
                    }
                for (const auto& path : observed.delta.added)
                    if (changed(path)) {
                        cached.reset();
                        return;
                    }
                for (const auto& path : observed.delta.removed)
                    if (changed(path)) {
                        cached.reset();
                        return;
                    }
                // Even a same-size write with restored timestamps is a real
                // event; the metadata-only binary hint may compare equal.
                for (const auto& path : observed.watch_paths)
                    if (changed(path)) {
                        cached.reset();
                        return;
                    }
            };
            revoke(state.stages.notice_check);
            // Resident cache maintenance can consume a watcher event before
            // the next public request. A retained stage must compare the
            // certified revision snapshot, not only this call's event list.
            const auto* current = state.session->verified_source_revisions_view();
            // Do not discard a changed portable source's previous membership
            // proof yet. The incremental check below will either reprove the
            // changed members or fall back to a complete portable check.
            if (state.stages.notice_check && !state.stages.notice_check->matches(current))
                state.stages.notice_check.reset();
        }
    }
    const bool warm = state.session != nullptr;
    std::string error;
    if (!state.session) {
        // Re-admission to this same canonical root certifies the new full
        // source generation. Keep previous Material data projections as
        // candidates and compare them to that new clean snapshot below.
        // Compiler proof and shader dependency invalidation remain separate.
        state.stages.clear_preparations(false, false);
        trace_native_validation("opening mutable Project session");
        ++state.session_admissions;
        state.session = ProjectSession::open(root, error);
        state.stages.font_source_proofs = {};
        if (state.session)
            state.session->enable_resident_cache_maintenance();
        trace_native_validation(state.session ? "mutable Project session opened"
                                              : "mutable Project session rejected");
        if (!state.session)
            trace_native_validation(error.c_str());
    }
    if (!state.session) {
        // The disk may be malformed, which strict mutable admission rejects.
        // Certification reads an invalid Project without admitting mutable state.
        trace_native_validation("starting cold invalid-Project validation");
        const auto cold = ProjectSession::validate_cold_project(root, error);
        trace_native_validation("cold invalid-Project validation returned");
        if (!cold)
            return Json::object({{"ok", false}, {"error", error}});
        auto result = response_for(
            *cold, false, {}, json_access::value_or(request, "compactValidationResponse", false));
        result["work"]["coldValidationFallback"] = true;
        result["work"]["semanticFallbackReasons"] = Json::array({"cold-invalid-project-admission"});
        if (!readmission_reason.empty())
            result["work"]["semanticFallbackReasons"].push_back(readmission_reason);
        result["work"]["sessionAdmissions"] = state.session_admissions;
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
        noveltea::authoring::count_validation_work<
            noveltea::authoring::WorkCounter::ValidationResponseSerializations>();
        result["work"]["endToEnd"] = work_counts_json(work_counts);
#endif
        return result;
    }
    trace_native_validation("starting resident Project validation");
    auto validated = [&] {
        ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                               "sessionAndSourceAuthority");
        noveltea::authoring::ScopedValidationStageTime<
            noveltea::authoring::WorkCounter::SessionValidationMicros>
            timed;
        return state.session->validate_clean_project(true, true);
    }();
    trace_native_validation("resident Project validation returned");
    if (std::getenv("NOVELTEA_CLI_CERTIFICATION") &&
        std::getenv("NOVELTEA_CLI_CERTIFICATION_UNPIN_ONCE")) {
        // Reproduce the valid-but-unpinned generation observed after a
        // Windows USN recovery. The public read-only CLI must retry once
        // rather than returning a transient conflict for unchanged sources.
        static bool injected = false;
        if (!injected) {
            injected = true;
            validated.deferred_exact_revisions.reset();
        }
    }
    // A request that did not ask for font inputs can still advance the
    // resident localization source generation. Invalidate its dependent
    // projection *now*, not only on the next request asking for coverage.
    // Otherwise a later unchanged request could reuse the prior generation.
    const auto semantic_work = state.session->validation_work();
    // The resident background writer may consume source events and revalidate
    // before this foreground request. Its semantic work counters then report
    // zero rechecks even though the previously certified Material projection
    // refers to a different physical YAML generation. Revoke the stale complete
    // Project and portable/notice inputs using exact observed membership,
    // without disturbing reusable per-program shader compiler outputs.
    if (state.stages.material_records &&
        state.stages.material_sources !=
            material_source_revisions(state.session->verified_source_revisions_view())) {
        state.stages.complete_project.reset();
        state.stages.portable_check.reset();
        state.stages.notice_check.reset();
    }
    // A previous idle validation may have already consumed a YAML source
    // mutation before the public request. Compare the authoritative input
    // generation, not just this request's semantic work counters. Binary
    // Asset edits do not alter this input projection.
    if (state.stages.font_inputs &&
        state.stages.stage_text_projection_sources !=
            stage_text_projection_revisions(state.session->verified_source_revisions_view()))
        state.stages.font_inputs.reset();
    if (state.stages.complete_project &&
        state.stages.complete_project_sources !=
            complete_project_source_revisions(state.session->verified_source_revisions_view()))
        state.stages.complete_project.reset();
    // Even a presentation-only YAML mutation must retire the complete
    // Project projection: a later text edit must not accidentally reuse the
    // version from before that saved record change. Physical text-source
    // reindexing alone does not affect normalized YAML fields.
    if (semantic_work.rechecked_records != 0 || semantic_work.localization_rebuilds != 0)
        state.stages.complete_project.reset();
    if (!validated.snapshot.valid || semantic_work.localization_rebuilds != 0 ||
        (!font_independent_source_change &&
         (semantic_work.global_stage_executions != 0 ||
          (semantic_work.global_stage_reuses == 0 &&
           (semantic_work.rechecked_records != 0 || semantic_work.rechecked_contributions != 0 ||
            semantic_work.reference_indexed_records != 0)))))
        state.stages.font_inputs.reset();
    auto result = response_for(validated.snapshot, warm, state.session->validation_work(),
                               json_access::value_or(request, "compactValidationResponse", false));
    result["cacheHit"] = validated.cache_hit;
    result["work"]["sessionAdmissions"] = state.session_admissions;
    if (!readmission_reason.empty())
        result["work"]["semanticFallbackReasons"].push_back(readmission_reason);
    // A malformed physical source invalidates the mutable session's complete
    // source proof. Return its certified diagnostics without asking for that
    // proof: downstream preparation is only allowed for valid Projects.
    // Computing it for invalid validation turns a workspace error into an
    // internal CLI failure (and hides the actionable YAML location).
    if (validated.snapshot.valid) {
        if (!validated.cache_hit && !validated.stages_json.empty())
            noveltea::tooling::restore_independent_stage_evidence(state.stages, root,
                                                                  validated.stages_json);
        if (!validated.deferred_exact_revisions)
            return Json::object({{"ok", false},
                                 {"kind", "conflict"},
                                 {"error", "Project source generation cannot be pinned."}});
        const auto effective =
            json_access::parse(validated.snapshot.normalized_json).value_or(Json::null());
        if (!effective.is_object())
            throw std::runtime_error("Native validation returned no normalized Project.");
        result["entrypointConfigured"] =
            effective.contains("entrypoint") && !effective.at("entrypoint").is_null();
        result["compiledEligible"] = Json(result.at("entrypointConfigured"));
        const noveltea::tooling::NativeDownstreamValidationSource source{
            root,
            *validated.deferred_exact_revisions,
            [&] { return state.session->verified_source_revisions_view(); },
            [&] { return state.session->source_watcher_proof_available(); },
            [&] { return state.session->source_watch_epoch(); },
            [&](Json& response) {
                ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                                       "completePreparation");
                noveltea::authoring::ScopedValidationStageTime<
                    noveltea::authoring::WorkCounter::CompleteProjectPreparationMicros>
                    timed;
                const auto prepared = state.session->prepare_complete_working(
                    state.session->working_revision(), {}, true, true);
                if (!prepared.accepted)
                    throw std::runtime_error("Native downstream Project preparation failed: " +
                                             prepared.error);
                const auto [reused, projected] = state.session->complete_project_assembly_work();
                response["work"]["completeProjectReused"] = reused;
                response["work"]["completeProjectProjected"] = projected;
                response["work"]["completeProjectSnapshotReads"] =
                    state.session->complete_project_snapshot_reads();
                return json_access::parse(prepared.complete_project_json).value();
            },
            [&](const Json& project) {
                return native_project_localization_view(
                    Json::object({{"locale", project.at("localization").at("sourceLocale")},
                                  {"allowSourceLocale", true},
                                  {"forFontCoverage", true}}),
                    *state.session, true);
            },
            [&](const Json& admitted) {
                return native_project_bundle(Json::object({{"action", "validation-source-check"},
                                                           {"admittedProject", admitted}}),
                                             state.session.get(), root);
            },
            [&](const std::vector<std::string>& changes) {
                return native_project_bundle(Json::object({{"action", "validation-source-recheck"},
                                                           {"sourcePaths", changes}}),
                                             state.session.get(), root);
            },
            [&](const std::string& id) {
                return state.session->validated_material_compiler_effective(id);
            },
            [&](const std::string& path, const std::string& revision) -> std::optional<Json> {
                if (!path.starts_with("records/rooms/") && !path.starts_with("records/maps/"))
                    return std::nullopt;
                const auto* observed = state.session->verified_observed_source(path);
                if (!observed || observed->revision != revision || !observed->yaml ||
                    !observed->yaml->accepted)
                    return std::nullopt;
                auto record = json_access::parse(observed->yaml->source_json).value();
                if (!record.is_object())
                    return std::nullopt;
                // Only the top-level Explorer label is runtime-independent.
                record.erase("label");
                return record;
            },
            [&](const std::string& path, const std::string& revision) {
                return layout_comment_independent_revision(*state.session, path, revision);
            }};
        noveltea::tooling::NativeDownstreamValidationOptions options{
            json_access::value_or(request, "includeFontCoverageInputs", false),
            json_access::value_or(request, "compactValidationResponse", false),
            result.at("compiledEligible").as<bool>(),
            font_independent_source_change,
            !readmission_reason.empty(),
            validated.stages_json,
            {semantic_work.rechecked_records, semantic_work.rechecked_contributions,
             semantic_work.reference_indexed_records, semantic_work.localization_rebuilds,
             semantic_work.global_stage_executions, semantic_work.global_stage_reuses}};
        options.emit_font_coverage_inputs =
            options.include_external_stages &&
            !json_access::value_or(request, "compactValidationResponse", false);
        if (!noveltea::tooling::validate_native_downstream(state.stages, source, options, result,
                                                           work_counts, physical_stages)) {
            state.session.reset();
            state.stages.clear_preparations();
            state.pending_generation.clear();
            state.pending_exact_revisions.clear();
            return Json::object(
                {{"ok", false},
                 {"kind", "conflict"},
                 {"error", "Project sources changed during validation preparation."}});
        }
        // Bind a successful diagnostic graph to the exact physical generation
        // consumed by downstream preparation; never mix separate admissions.
        // Validate the source generation after all source-derived work. The
        // observation certifies exact text hashes used by the fast generator;
        // the generator still hashes binary Assets independently.
        const auto preparation_conflict = [&]() -> Json {
            // A subsequent public read-only retry must enter through new
            // authority, not reuse an unpinned deferred snapshot.
            state.session.reset();
            state.stages.clear_preparations();
            state.pending_generation.clear();
            state.pending_exact_revisions.clear();
            return Json::object(
                {{"ok", false},
                 {"kind", "conflict"},
                 {"error", "Project sources changed during validation preparation."}});
        };
        if (std::getenv("NOVELTEA_CLI_CERTIFICATION") &&
            std::getenv("NOVELTEA_CLI_CERTIFICATION_LOSE_WATCHER_ONCE")) {
            // Certify the public recovery path for a lost USN/FSEvents/inotify
            // epoch after semantic validation but before publication.
            static bool injected = false;
            if (!injected) {
                injected = true;
                state.session->source_watch_coverage_lost();
            }
        }
        if (!fence_resident_sources(*state.session))
            return preparation_conflict();
        std::map<std::string, std::string> post_revisions;
        try {
            ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                                   "sourceGeneration");
            noveltea::authoring::ScopedValidationStageTime<
                noveltea::authoring::WorkCounter::SourceGenerationMicros>
                timed;
            result["sourceGeneration"] = native_project_source_generation(
                *state.session, root, true, "validation-preparation-generation", &post_revisions,
                &*validated.deferred_exact_revisions);
        } catch (const std::exception&) {
            state.session->source_watch_coverage_lost();
            return preparation_conflict();
        }
        if (!fence_resident_sources(*state.session))
            return preparation_conflict();
        // The Project session owns the exact generation and elected quiet-window
        // publication. Its callback references resident, already-certified stage
        // inputs rather than building and serializing the ledger on every edit.
        const bool stage_inputs_ready =
            json_access::value_or(request, "includeFontCoverageInputs", false) &&
            state.stages.portable_check && state.stages.notice_check && state.stages.font_inputs &&
            state.stages.material_records && state.stages.material_assets &&
            !result.contains("portableFailure") && !result.contains("noticeValidationFailure");
        const bool published = [&] {
            ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                                   "deferredPublication");
            noveltea::authoring::ScopedValidationStageTime<
                noveltea::authoring::WorkCounter::DeferredPublicationMicros>
                timed;
            noveltea::authoring::count_validation_work<
                noveltea::authoring::WorkCounter::DeferredPublications>();
            return state.session->publish_deferred_clean_validation(
                validated, post_revisions, "null",
                stage_inputs_ready ? std::function<std::string()>([&state] {
                    return noveltea::tooling::serialize_stage_ledger(state.stages);
                })
                                   : std::function<std::string()>{});
        }();
        if (!published)
            return preparation_conflict();
        state.pending_generation = result.at("sourceGeneration").as<std::string>();
        state.pending_exact_revisions = std::move(post_revisions);
    } else if (!fence_resident_sources(*state.session, true)) {
        return Json::object({{"ok", false},
                             {"kind", "conflict"},
                             {"error", "Project sources changed during validation."}});
    }
    work_counts.setSemanticWork(state.session->validation_work().rechecked_contributions,
                                state.session->validation_work().reference_indexed_records,
                                state.session->validation_work().localization_rebuilds);
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::ValidationResponseSerializations>();
    result["work"]["endToEnd"] = work_counts_json(work_counts);
#endif
    result["work"]["sourceCaptures"] = state.session->source_capture_count() - captures_before;
    result["work"]["localizationRecordsReused"] =
        state.session->localization_record_cache_hits() - record_hits_before;
    result["work"]["localizationSourcePathsReused"] =
        state.session->localization_source_path_cache_hits() - source_hits_before;
    if (json_access::value_or(request, "finalizeSourceGenerationProof", false) &&
        validated.snapshot.valid) {
        const auto started = std::chrono::steady_clock::now();
        const bool proven = [&] {
            ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                                   "finalPublicationProof");
            return final_source_generation_matches(state, root, state.pending_generation);
        }();
        if (!proven) {
            noveltea::authoring::trace_source_proof_event("validation-final", "conflict");
            state.session.reset();
            state.stages.clear_preparations(false, false);
            state.pending_generation.clear();
            state.pending_exact_revisions.clear();
            return Json::object({{"ok", false},
                                 {"kind", "conflict"},
                                 {"error", "Project sources changed during validation."}});
        }
        result["finalSourceGenerationProven"] = true;
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
        result["work"]["endToEnd"] = work_counts_json(work_counts);
        result["work"]["finalProofRequestMicros"] =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() -
                                                                  started)
                .count();
#endif
    }
    result["work"]["physicalStages"] = std::move(physical_stages);
    if (json_access::value_or(request, "compactValidationResponse", false)) {
        // The public CLI consumes final diagnostics/coverage/compiler evidence,
        // not the large intermediate Message and Material input projections.
        // The elected writer retains these independently in the owner state.
        if (result.contains("fontCoverageResult"))
            result.erase("fontCoverageInputs");
        if (result.contains("materialCompilerPrograms")) {
            result["hasMaterialCompilerPrograms"] = !result.at("materialCompilerPrograms").empty();
            result.erase("materialCompilerPrograms");
        }
        result.erase("materialEffectiveInputs");
    }
    return result;
}

} // namespace

namespace noveltea::tooling {

void release_native_disk_validation_owner() noexcept
{
    auto* owner = resident_slot();
    if (!owner)
        return;
    try {
        std::scoped_lock lock(owner->mutex);
        // Shutdown flush must run while record contracts, cached source
        // analyses and other function-local validation statics are alive.
        // Waiting for the OwnerValidation static destructor is too late.
        owner->session.reset();
        owner->stages.clear_preparations();
        owner->root.clear();
        owner->pending_generation.clear();
        owner->location_generation.clear();
        owner->diagnostic_locations.clear();
    } catch (...) {
        // The optional ledger must not prevent a CLI process from exiting.
    }
}

} // namespace noveltea::tooling

extern "C" std::uint64_t noveltea_tooling_native_disk_project_validation_json(
    const std::uint8_t* request, std::uint64_t request_size, std::uint8_t* response,
    std::uint64_t response_capacity)
{
    std::string serialized;
    try {
        if (!request && request_size != 0)
            throw std::runtime_error("Native disk validation request is absent.");
        auto result = validate(std::string_view(reinterpret_cast<const char*>(request),
                                                static_cast<std::size_t>(request_size)));
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
        // Serialize only once. The profiling field starts as zero; patch its
        // numeric value into the serialized bytes afterward instead of
        // traversing the entire diagnostic JSON a second time.
        const auto started = std::chrono::steady_clock::now();
        serialized = json_access::dump(result);
        if (result.contains("work") && result["work"].contains("endToEnd")) {
            constexpr std::string_view marker = "\"validationResponseSerializationMicros\":0";
            const auto position = serialized.find(marker);
            if (position != std::string::npos) {
                const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(
                                        std::chrono::steady_clock::now() - started)
                                        .count();
                serialized.replace(position + marker.size() - 1, 1, std::to_string(micros));
            }
        }
#else
        serialized = json_access::dump(result);
#endif
    } catch (const std::exception& error) {
        serialized = json_access::dump(Json::object({{"ok", false}, {"error", error.what()}}));
    }
    const auto required = static_cast<std::uint64_t>(serialized.size());
    if (response && response_capacity >= required)
        std::memcpy(response, serialized.data(), serialized.size());
    return required;
}
