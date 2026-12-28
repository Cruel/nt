#include "tooling_native_project_downstream_validation.hpp"

#include "../project_authoring/native_compiled_project.hpp"
#include "../project_authoring/native_compiled_project_save_contract.hpp"
#include "../project_authoring/working_validation_error.hpp"
#include "../project_authoring/source_authority.hpp"
#include "../project_authoring/material_semantics.hpp"
#include "../project_authoring/room_session.hpp"

#include <noveltea/core/fingerprint.hpp>
#include <noveltea/core/json_access.hpp>
#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/rich_text.hpp>
#include <noveltea/core/typography.hpp>
#include <noveltea/text/font.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#if !defined(__MINGW32__)
#include <winioctl.h>
#endif
#endif

namespace noveltea::tooling {

namespace json_access = noveltea::core::json_access;

bool notice_fences_current(const Json& projection, const std::filesystem::path& root);

void trace_native_validation(const char* stage)
{
    const char* trace = std::getenv("NOVELTEA_CLI_TRACE");
    if (trace != nullptr && std::strcmp(trace, "1") == 0) {
        std::fprintf(stderr, "[native-disk-validation] %s\n", stage);
        std::fflush(stderr);
    }
}

// Physical Material/Asset YAML membership is part of the Material projection,
// even when a resident idle cache writer observed the event before the next
// public request. Compare the entire current map: checking only previously
// watched paths cannot detect a newly added Material.
std::map<std::string, std::string>
material_source_revisions(const std::map<std::string, std::string>* revisions)
{
    std::map<std::string, std::string> inputs;
    if (!revisions)
        return inputs;
    for (const auto& [path, revision] : *revisions)
        if ((path.starts_with("records/materials/") || path.starts_with("records/assets/")) &&
            path.ends_with(".yaml") && revision != "absent")
            inputs.emplace(path, revision);
    return inputs;
}

// Unlike the Material shader projection, the complete normalized Project
// depends on *all* authored record, manifest and localization source members.
// An idle writer can consume those changes before foreground semantic work is
// measured, so work counters alone cannot certify a retained Project object.
std::map<std::string, std::string>
complete_project_source_revisions(const std::map<std::string, std::string>* revisions)
{
    std::map<std::string, std::string> inputs;
    if (!revisions)
        return inputs;
    for (const auto& [path, revision] : *revisions)
        if (revision != "absent" && (path.ends_with(".yaml") || path.ends_with(".yml") ||
                                     (path.starts_with("i18n/") && path.ends_with(".json"))))
            inputs.emplace(path, revision);
    return inputs;
}

std::map<std::string, std::string>
compiled_semantic_source_revisions(const std::map<std::string, std::string>* revisions)
{
    auto inputs = complete_project_source_revisions(revisions);
    if (revisions)
        for (const auto& [path, revision] : *revisions)
            if (revision != "absent" &&
                (path.ends_with(".lua") || path.ends_with(".rml") || path.ends_with(".rcss") ||
                 path.starts_with("assets/models/") || path.starts_with("shaders/")))
                inputs.emplace(path, revision);
    return inputs;
}

// Stage Text uses the owning Composition's closed style domain. Unlike a
// Room presentation-only edit, a Stage/Composition edit can alter shaping
// inputs without changing the old global localization contribution counters.
std::map<std::string, std::string>
stage_text_projection_revisions(const std::map<std::string, std::string>* revisions)
{
    std::map<std::string, std::string> inputs;
    if (revisions)
        for (const auto& [path, revision] : *revisions)
            if (revision != "absent" &&
                (path == "typography.yaml" || path.starts_with("records/stages/") ||
                 path.starts_with("records/compositions/") || path.starts_with("i18n/")))
                inputs.emplace(path, revision);
    return inputs;
}

namespace {

bool valid_font_fingerprint(std::string_view value)
{
    constexpr std::string_view prefix = "xxh3-128:";
    if (!value.starts_with(prefix) || value.size() != prefix.size() + 32)
        return false;
    return std::all_of(value.begin() + prefix.size(), value.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

bool font_projection_keys_match(const FontCoverageProjection& left,
                                const FontCoverageProjection& right)
{
    if (left.locales.size() != right.locales.size())
        return false;
    for (std::size_t i = 0; i < left.locales.size(); ++i) {
        const auto& a = left.locales[i];
        const auto& b = right.locales[i];
        if (a.locale != b.locale || a.supported != b.supported ||
            a.has_active_text != b.has_active_text ||
            a.locale_fingerprint != b.locale_fingerprint || a.font_sources != b.font_sources)
            return false;
    }
    return true;
}

Json font_coverage_projection_to_keys_json(const FontCoverageProjection& projection)
{
    Json keys = Json::array();
    for (const auto& locale : projection.locales)
        keys.push_back(Json::object({{"locale", locale.locale},
                                     {"supported", locale.supported},
                                     {"hasActiveText", locale.has_active_text},
                                     {"fingerprint", locale.locale_fingerprint},
                                     {"fontSources", locale.font_sources}}));
    return keys;
}

std::optional<FontCoverageProjection> restore_font_coverage_keys_json(const Json& keys)
{
    if (!keys.is_array() || keys.size() > 256)
        return std::nullopt;
    FontCoverageProjection projection;
    projection.materialized = false;
    projection.locales.reserve(keys.size());
    std::set<std::string> seen;
    for (const auto& item : keys.array_range()) {
        if (!item.is_object() || item.size() != 5 || !item.at("locale").is_string() ||
            !item.at("supported").is_bool() || !item.at("hasActiveText").is_bool() ||
            !item.at("fingerprint").is_string() || !item.at("fontSources").is_array())
            return std::nullopt;
        FontCoverageLocaleInput locale;
        locale.locale = item.at("locale").as<std::string>();
        if (locale.locale.empty() || !seen.insert(locale.locale).second)
            return std::nullopt;
        locale.supported = item.at("supported").as<bool>();
        locale.has_active_text = item.at("hasActiveText").as<bool>();
        locale.locale_fingerprint = item.at("fingerprint").as<std::string>();
        if (!valid_font_fingerprint(locale.locale_fingerprint))
            return std::nullopt;
        std::set<std::string> sources;
        for (const auto& font : item.at("fontSources").array_range()) {
            if (!font.is_string())
                return std::nullopt;
            sources.insert(font.as<std::string>());
        }
        sources.insert(std::string(noveltea::kSystemFontAsset));
        locale.font_sources.assign(sources.begin(), sources.end());
        projection.locales.push_back(std::move(locale));
    }
    return projection;
}

Json font_coverage_projection_to_json(const FontCoverageProjection& projection)
{
    Json result = Json::array();
    for (const auto& locale : projection.locales) {
        Json messages = Json::array();
        for (const auto& message : locale.messages) {
            Json entry = Json::object({{"messageId", message.message_id},
                                       {"sourcePath", message.source_path},
                                       {"text", message.text}});
            if (message.font_stack_index != FontCoverageMessageUse::kDefaultIndex)
                entry["fonts"] = locale.font_stacks.at(message.font_stack_index);
            if (message.style_index != FontCoverageMessageUse::kDefaultIndex) {
                const auto& style = locale.styles.at(message.style_index);
                if (style.explicit_typography) {
                    entry["fontSize"] = style.font_size;
                    entry["letterSpacing"] = style.letter_spacing;
                    entry["openTypeFeatures"] = style.open_type_features;
                    if (!style.text_style.empty())
                        entry["textStyle"] = style.text_style;
                    entry["styleSignature"] = style.style_signature;
                }
            }
            messages.push_back(std::move(entry));
        }
        result.push_back(Json::object({{"locale", locale.locale},
                                       {"supported", locale.supported},
                                       {"hasActiveText", locale.has_active_text},
                                       {"fonts", locale.default_fonts},
                                       {"fingerprint", std::string{}},
                                       {"messages", std::move(messages)}}));
    }
    return result;
}

} // namespace

FontCoverageProjection
native_font_coverage_projection(const NativeDownstreamValidationSource& source,
                                const Json& project);

bool can_reuse_font_result(const NativeDownstreamValidationCache& state,
                           const NativeDownstreamValidationSource& source)
{
    if (!state.certified_font_result || !state.certified_font_inputs || !state.font_inputs ||
        (state.certified_font_inputs != state.font_inputs &&
         !font_projection_keys_match(*state.certified_font_inputs, *state.font_inputs)) ||
        !source.watcher_proven() || state.certified_system_font_generation == 0 ||
        state.certified_system_font_generation !=
            noveltea::tooling::retained_font_system_sources_generation())
        return false;
    const auto* current = source.revisions();
    if (!current)
        return false;
    for (const auto& [path, revision] : state.certified_font_sources) {
        const auto found = current->find(path);
        if (found == current->end() || found->second != revision)
            return false;
    }
    return true;
}

void validate_or_reuse_font_result(NativeDownstreamValidationCache& state,
                                   const NativeDownstreamValidationSource& source, Json& result)
{
    if (can_reuse_font_result(state, source)) {
        result["fontCoverageResult"] = *state.certified_font_result;
        result["work"]["fontCoverageRuns"] = 0;
        result["work"]["fontCoverageReusedLocales"] = state.font_inputs->locales.size();
        return;
    }
    const auto materialize_on_miss = [&]() -> const FontCoverageProjection* {
        if (!state.complete_project) {
            state.complete_project = source.prepare_complete_project(result);
            state.complete_project_sources = complete_project_source_revisions(source.revisions());
            state.complete_project_compiler_sources =
                compiled_semantic_source_revisions(source.revisions());
        }
        noveltea::authoring::count_validation_work<
            noveltea::authoring::WorkCounter::FontPreparations>();
        state.font_inputs = std::make_shared<const FontCoverageProjection>(
            native_font_coverage_projection(source, *state.complete_project));
        return state.font_inputs.get();
    };
    result["fontCoverageResult"] = [&] {
        noveltea::authoring::ScopedValidationStageTime<
            noveltea::authoring::WorkCounter::FontCoverageMicros>
            timed;
        return noveltea::tooling::validate_font_coverage_structured(
            source.root, *state.font_inputs, source.revisions(),
            state.current_font_proofs(source.watch_epoch()), materialize_on_miss);
    }();
    const auto work =
        json_access::value_or(result["fontCoverageResult"], "work", Json(Json::object()));
    result["work"]["fontCoverageRuns"] = json_access::value_or(work, "executedLocales", 0);
    result["work"]["fontCoverageReusedLocales"] = json_access::value_or(work, "reusedLocales", 0);
    state.certified_font_result.reset();
    state.certified_system_font_generation = 0;
    state.certified_font_inputs.reset();
    state.certified_font_sources.clear();
    // A deterministic missing-glyph diagnostic is as reusable as successful
    // coverage. Only uncertain execution/source failures (ok=false) must
    // re-enter the tool when the Project and font generations are unchanged.
    if (!json_access::value_or(result["fontCoverageResult"], "ok", false) ||
        !source.watcher_proven())
        return;
    const auto* revisions = source.revisions();
    if (!revisions)
        return;
    for (const auto& locale : state.font_inputs->locales) {
        for (const auto& path : locale.font_sources) {
            if (path == noveltea::kSystemFontAsset)
                continue; // Separately fenced by the system-font proof generation.
            if (!path.starts_with("project:/"))
                return; // Unknown external font binding: full physical check.
            const auto relative = path.substr(std::string_view("project:/").size());
            const auto found = revisions->find(relative);
            if (found == revisions->end() ||
                (!found->second.starts_with("physical:") &&
                 !(source.working_shaders && found->second.starts_with("xxh3-128:"))))
                return;
            state.certified_font_sources.emplace(relative, found->second);
        }
    }
    const auto system_generation = noveltea::tooling::retained_font_system_sources_generation();
    if (system_generation == 0)
        return;
    state.certified_system_font_generation = system_generation;
    state.certified_font_inputs = state.font_inputs;
    state.certified_font_result = result["fontCoverageResult"];
}

NativeDownstreamValidationCache::ExternalCheck
capture_external_check(Json inputs, std::set<std::string> watched,
                       const std::map<std::string, std::string>& revisions)
{
    NativeDownstreamValidationCache::ExternalCheck check{std::move(inputs), std::move(watched), {}};
    for (const auto& path : check.watched_paths)
        check.source_revisions.emplace(path, revisions.at(path));
    return check;
}

Json stage_ledger(const NativeDownstreamValidationCache& state)
{
    noveltea::authoring::ScopedValidationStageTime<
        noveltea::authoring::WorkCounter::StageLedgerMicros>
        timed;
    noveltea::authoring::ScopedValidationStageTime<
        noveltea::authoring::WorkCounter::StageLedgerConstructionMicros>
        construction;
    if (!state.portable_check || !state.notice_check || !state.font_inputs ||
        !state.material_records || !state.material_assets)
        return nullptr;
    Json projection = Json::object(
        {{"fontCoverageKeys", font_coverage_projection_to_keys_json(*state.font_inputs)},
         {"materialCompilerPrograms", state.material_programs},
         {"materialEffectiveInputs", state.material_effective}});
    return Json::object(
        {{"projection", std::move(projection)},
         {"projectionSources", state.external_projection_sources},
         {"portable", Json::object({{"inputs", state.portable_check->inputs},
                                    {"paths", state.portable_check->watched_paths},
                                    {"revisions", state.portable_check->source_revisions}})},
         {"notices", Json::object({{"inputs", state.notice_check->inputs},
                                   {"paths", state.notice_check->watched_paths},
                                   {"revisions", state.notice_check->source_revisions}})},
         {"materials", *state.material_records},
         {"assets", *state.material_assets},
         {"materialSources", state.material_sources},
         {"stageTextProjectionSources", state.stage_text_projection_sources},
         {"spatialCompiler",
          state.spatial_diagnostics && state.spatial_mask_inputs &&
                  state.spatial_sources == state.spatial_mask_sources
              ? Json(Json::object(
                    {{"sources", state.spatial_sources},
                     {"diagnostics", *state.spatial_diagnostics},
                     {"maskInputs", *state.spatial_mask_inputs},
                     {"labelIndependentRecords", state.spatial_label_independent_records},
                     {"layoutTextProofs", state.spatial_layout_text_proofs}}))
              : Json::null()},
         {"fonts", noveltea::tooling::font_coverage_ledger_json()},
         {"shaders", state.shader_cache.ledger()}});
}

std::string serialize_stage_ledger(const NativeDownstreamValidationCache& state)
{
    const auto stages = stage_ledger(state);
    noveltea::authoring::ScopedValidationStageTime<
        noveltea::authoring::WorkCounter::StageLedgerJsonSerializationMicros>
        timed;
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::StageLedgerSerializations>();
    auto serialized = json_access::dump(stages);
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::StageLedgerBytesSerialized>(serialized.size());
    return serialized;
}

void validate_material_stage(NativeDownstreamValidationCache& state,
                             const std::filesystem::path& root, const Json& programs,
                             const Json& effective,
                             const std::map<std::string, std::string>& revisions, Json& result,
                             const WorkingShaderSources* working,
                             const std::function<void()>& checkpoint)
{
    noveltea::tooling::MaterialShaderValidationCache::Work shader_work;
    const auto stage = state.shader_cache.reuse_certified_stage(root, programs, effective,
                                                                revisions, working != nullptr);
    result["work"]["shaderStageReuses"] = stage ? 1 : 0;
    result["work"]["shaderValidationCalls"] = stage ? 0 : 1;
    result["materialCompilerResult"] = stage ? stage->compiled : [&] {
        noveltea::authoring::ScopedValidationStageTime<
            noveltea::authoring::WorkCounter::ShaderValidationMicros>
            timed;
        return state.shader_cache.validate(root, programs, revisions, shader_work, working,
                                           checkpoint);
    }();
    const auto& compiled = result.at("materialCompilerResult");
    if (json_access::value_or(compiled, "ok", false) &&
        json_access::value_or(compiled, "success", false)) {
        result["materialReflectionDiagnostics"] =
            stage ? stage->reflections
                  : state.shader_cache.reflected_materials(compiled, effective, shader_work,
                                                           checkpoint);
        if (!stage)
            state.shader_cache.certify_stage(root, programs, effective, revisions,
                                             {compiled, result.at("materialReflectionDiagnostics")},
                                             shader_work, working != nullptr);
    }
    result["work"]["shaderCompileRuns"] = shader_work.compiler_runs;
    result["work"]["shaderProgramsReused"] = shader_work.reused_programs;
    result["work"]["shaderOutputProofs"] = shader_work.output_proofs;
    result["work"]["materialInterfaceValidations"] = shader_work.interface_validations;
    result["work"]["materialInterfaceReuses"] = shader_work.interface_reuses;
}

// Only label-independent records from the exact external projection
// generation may authorize reuse. A projection-only caller has no
// compiled-spatial evidence, so these proofs must be independent of it.
void capture_external_projection_records(NativeDownstreamValidationCache& state,
                                         const NativeDownstreamValidationSource& source,
                                         const SourceRevisions* previous_sources = nullptr)
{
    if (!previous_sources || state.external_projection_label_independent_records.empty()) {
        state.external_projection_label_independent_records.clear();
        for (const auto& [path, revision] : state.external_projection_sources)
            if (auto record = source.label_independent_record(path, revision))
                state.external_projection_label_independent_records.emplace(path,
                                                                            std::move(*record));
        return;
    }
    for (auto it = state.external_projection_label_independent_records.begin();
         it != state.external_projection_label_independent_records.end();) {
        if (!state.external_projection_sources.contains(it->first))
            it = state.external_projection_label_independent_records.erase(it);
        else
            ++it;
    }
    for (const auto& [path, revision] : state.external_projection_sources) {
        const auto prev = previous_sources->find(path);
        if (prev != previous_sources->end() && prev->second == revision &&
            state.external_projection_label_independent_records.contains(path))
            continue;
        if (auto record = source.label_independent_record(path, revision))
            state.external_projection_label_independent_records.insert_or_assign(
                path, std::move(*record));
        else
            state.external_projection_label_independent_records.erase(path);
    }
}

bool restore_stages(NativeDownstreamValidationCache& state,
                    const NativeDownstreamValidationSource& source, std::string_view serialized,
                    Json& result, bool retain_resident = false,
                    bool emit_font_coverage_inputs = false)
{
    if (retain_resident) {
        // An unchanged semantic generation or certified presentation-only
        // Room/Map edit cannot modify the portable, notice, Material or
        // localization source projections.
        // Retained external paths were proved by the authoritative source
        // observation and remain fenced, with a full exact-scan fallback when
        // the host monitor is unavailable. Font and shader byte proofs are
        // checked by their own stages below.
        const auto* current = source.revisions();
        if (!current || !state.portable_check || !state.notice_check || !state.font_inputs ||
            !state.material_records || !state.material_assets ||
            state.material_sources != material_source_revisions(current) ||
            state.stage_text_projection_sources != stage_text_projection_revisions(current) ||
            !state.portable_check->matches_portable(current) ||
            !state.notice_check->matches(current) ||
            !notice_fences_current(state.notice_check->inputs, source.root))
            return false;
        if (emit_font_coverage_inputs) {
            if (!state.font_inputs->materialized) {
                if (!state.complete_project) {
                    state.complete_project = source.prepare_complete_project(result);
                    state.complete_project_sources = complete_project_source_revisions(current);
                    state.complete_project_compiler_sources =
                        compiled_semantic_source_revisions(current);
                }
                state.font_inputs = std::make_shared<const FontCoverageProjection>(
                    native_font_coverage_projection(source, *state.complete_project));
            }
            result["fontCoverageInputs"] = font_coverage_projection_to_json(*state.font_inputs);
        }
        result["materialCompilerPrograms"] = state.material_programs;
        result["materialEffectiveInputs"] = state.material_effective;
        result["work"]["retainedStageProjections"] = 1;
        // The independently certified stages also cover presentation-only edits.
        // Advance their generation now so a later exact cache hit can reuse them.
        state.external_projection_sources = complete_project_source_revisions(current);
    } else {
        if (serialized.empty())
            return false;
        try {
            const auto ledger = json_access::parse(serialized).value();
            if (!ledger.is_object() || ledger.size() != 11 ||
                !ledger.at("projection").is_object() || ledger.at("projection").size() != 3 ||
                !ledger.at("materials").is_object() || !ledger.at("assets").is_object() ||
                !ledger.at("materialSources").is_object())
                throw std::runtime_error("Malformed external validation ledger.");
            const auto& projection = ledger.at("projection");
            if (!projection.contains("fontCoverageKeys") ||
                !projection.at("fontCoverageKeys").is_array() ||
                !projection.at("materialCompilerPrograms").is_object() ||
                !projection.at("materialEffectiveInputs").is_object())
                throw std::runtime_error("Malformed external validation projection.");
            const auto restored_font_keys =
                restore_font_coverage_keys_json(projection.at("fontCoverageKeys"));
            if (!restored_font_keys)
                throw std::runtime_error("Malformed compact font coverage projection keys.");
            const auto* revisions = source.revisions();
            if (!revisions)
                throw std::runtime_error("No verified external validation source revision.");
            const auto projection_sources = ledger.at("projectionSources").as<SourceRevisions>();
            if (projection_sources != complete_project_source_revisions(revisions))
                throw std::runtime_error("Stale external input projection generation.");
            // The saved Material program projection is valid only for the
            // exact physical set of Material and Asset YAML inputs it was
            // built against. Other external stages have independent keys.
            // Without this comparison, a cold or background validation can
            // import the old programs after adding a Material record.
            const auto sources =
                ledger.at("materialSources").as<std::map<std::string, std::string>>();
            if (sources != material_source_revisions(revisions))
                throw std::runtime_error("Stale Material stage source generation.");
            const auto text_sources =
                ledger.at("stageTextProjectionSources").as<std::map<std::string, std::string>>();
            if (text_sources != stage_text_projection_revisions(revisions))
                throw std::runtime_error("Stale Stage Text font projection source generation.");
            const auto check =
                [&](const Json& value) -> NativeDownstreamValidationCache::ExternalCheck {
                if (!value.is_object() || value.size() != 3 || !value.at("inputs").is_object() ||
                    !value.at("paths").is_array() || !value.at("revisions").is_object())
                    throw std::runtime_error("Malformed external validation ledger.");
                auto paths = value.at("paths").as<std::set<std::string>>();
                auto saved = value.at("revisions").as<std::map<std::string, std::string>>();
                if (saved.size() != paths.size())
                    throw std::runtime_error("Malformed external validation source proofs.");
                for (const auto& path : paths) {
                    const auto current = revisions->find(path);
                    if (current == revisions->end() || !saved.contains(path) ||
                        current->second != saved.at(path))
                        throw std::runtime_error("Stale external validation source proof.");
                }
                return {value.at("inputs"), std::move(paths), std::move(saved)};
            };
            const auto portable = check(ledger.at("portable"));
            const auto notices = check(ledger.at("notices"));
            if (!portable.matches_portable(revisions))
                throw std::runtime_error("Stale portable workflow membership proof.");
            if (!notice_fences_current(notices.inputs, source.root))
                throw std::runtime_error("Stale distribution notice proof.");
            noveltea::tooling::MaterialShaderValidationCache restored_shaders;
            if (!restored_shaders.restore_ledger(source.root, ledger.at("shaders")) ||
                !noveltea::tooling::restore_font_coverage_ledger_json(ledger.at("fonts")))
                throw std::runtime_error("Malformed font or shader validation evidence.");
            state.shader_cache = std::move(restored_shaders);
            state.portable_check = portable;
            state.notice_check = notices;
            state.material_records = ledger.at("materials");
            state.material_assets = ledger.at("assets");
            state.material_sources = sources;
            state.material_programs = projection.at("materialCompilerPrograms");
            state.material_effective = projection.at("materialEffectiveInputs");
            state.font_inputs = std::make_shared<const FontCoverageProjection>(*restored_font_keys);
            state.stage_text_projection_sources = text_sources;
            // Import semantic compiler evidence only for its exact verified
            // source set. Never stamp stale diagnostics with a new generation.
            // Mask bytes are independently inspected and fenced below.
            const auto& spatial = ledger.at("spatialCompiler");
            if (spatial.is_object() && spatial.size() == 5 && spatial.at("sources").is_object() &&
                spatial.at("diagnostics").is_array() && spatial.at("maskInputs").is_object() &&
                spatial.at("labelIndependentRecords").is_object() &&
                spatial.at("layoutTextProofs").is_object()) {
                const auto compiler_sources =
                    spatial.at("sources").as<std::map<std::string, std::string>>();
                // The ledger records content digests. A fresh owner's observed revisions
                // identify binary Assets only by size and mtime, so compare exact ones.
                if (compiler_sources ==
                        compiled_semantic_source_revisions(&source.exact_revisions) &&
                    std::ranges::all_of(
                        spatial.at("diagnostics").array_range(), [](const Json& item) {
                            return item.is_object() && item.contains("code") &&
                                   item.at("code").is_string() && item.contains("path") &&
                                   item.at("path").is_string() && item.contains("message") &&
                                   item.at("message").is_string() &&
                                   json_access::value_or(item, "severity", std::string("")) ==
                                       "error";
                        })) {
                    state.spatial_sources = compiler_sources;
                    state.spatial_diagnostics = spatial.at("diagnostics");
                    state.spatial_mask_inputs = spatial.at("maskInputs");
                    state.spatial_mask_sources = compiler_sources;
                    state.spatial_label_independent_records =
                        spatial.at("labelIndependentRecords").as<std::map<std::string, Json>>();
                    state.spatial_layout_text_proofs =
                        spatial.at("layoutTextProofs").as<std::map<std::string, std::string>>();
                }
            }
            // A cold ledger hit can restore independent stage evidence without ever
            // constructing the complete Project. Pin that evidence to the entire
            // verified YAML/localization generation for later resident reuse.
            state.external_projection_sources = projection_sources;
            capture_external_projection_records(state, source);
            result["materialCompilerPrograms"] = state.material_programs;
            result["materialEffectiveInputs"] = state.material_effective;
            if (emit_font_coverage_inputs) {
                if (!state.complete_project) {
                    state.complete_project = source.prepare_complete_project(result);
                    state.complete_project_sources = complete_project_source_revisions(revisions);
                    state.complete_project_compiler_sources =
                        compiled_semantic_source_revisions(revisions);
                }
                state.font_inputs = std::make_shared<const FontCoverageProjection>(
                    native_font_coverage_projection(source, *state.complete_project));
                result["fontCoverageInputs"] = font_coverage_projection_to_json(*state.font_inputs);
            }
        } catch (...) {
            // An optional, stale or malformed persisted stage cannot revoke
            // otherwise proven resident Material/shader candidates. The fallback
            // below rechecks every candidate against its exact current inputs.
            return false;
        }
    }
    result["work"]["portableSourceReuses"] = 1;
    result["work"]["noticeValidationReuses"] = 1;
    result["work"]["noticeValidationRuns"] = 0;
    result["work"]["fontInputReuses"] = 1;
    result["work"]["materialInputReuses"] = 1;
    return true;
}

void restore_independent_stage_evidence(NativeDownstreamValidationCache& state,
                                        const std::filesystem::path& root,
                                        std::string_view serialized)
{
    // An offline source edit invalidates the old Project-wide projections.
    // Only the font and shader ledgers carry independent input/output keys:
    // each validator re-proves those keys when its new inputs are submitted.
    // Never import the old portable, notice or Material projection here.
    try {
        const auto ledger = json_access::parse(serialized).value();
        if (!ledger.is_object() || (ledger.size() != 8 && ledger.size() != 9 &&
                                    ledger.size() != 10 && ledger.size() != 11))
            return;
        state.shader_cache.restore_ledger(root, ledger.at("shaders"));
        noveltea::tooling::restore_font_coverage_ledger_json(ledger.at("fonts"));
    } catch (...) {
        // Optional acceleration only; a malformed stage is a normal miss.
    }
}

void hydrate_working_stage_evidence(NativeDownstreamValidationCache& state,
                                    const std::filesystem::path& root)
{
    if (const auto ledger = authoring::read_saved_validation_stage_ledger(root))
        restore_independent_stage_evidence(state, root, *ledger);
}

// Distribution notices are physical authored inputs, not YAML fragments.
// Keep the CLI's text/size/control policy at the native Project admission
// boundary, rather than treating a successful portable copy as validation.
bool valid_notice_utf8(std::string_view bytes, bool& prohibited_controls)
{
    prohibited_controls = false;
    for (std::size_t i = 0; i < bytes.size();) {
        const auto lead = static_cast<unsigned char>(bytes[i]);
        std::size_t count = 1;
        char32_t codepoint = lead;
        if (lead >= 0xf0 && lead <= 0xf4) {
            count = 4;
            codepoint = lead & 0x07;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            count = 3;
            codepoint = lead & 0x0f;
        } else if (lead >= 0xc2 && lead <= 0xdf) {
            count = 2;
            codepoint = lead & 0x1f;
        } else if (lead >= 0x80) {
            return false;
        }
        if (i + count > bytes.size())
            return false;
        for (std::size_t offset = 1; offset < count; ++offset) {
            const auto next = static_cast<unsigned char>(bytes[i + offset]);
            if ((next & 0xc0) != 0x80)
                return false;
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        if ((count == 2 && codepoint < 0x80) || (count == 3 && codepoint < 0x800) ||
            (count == 4 && codepoint < 0x10000) || codepoint > 0x10ffff ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff))
            return false;
        if ((codepoint < 32 && codepoint != 9 && codepoint != 10 && codepoint != 13) ||
            (codepoint >= 127 && codepoint <= 159))
            prohibited_controls = true;
        i += count;
    }
    return true;
}

std::optional<std::string> native_distribution_notice_error(const std::filesystem::path& root,
                                                            const Json& project)
{
    std::map<std::string, std::pair<std::string, bool>> notices;
    const auto add = [&](const Json& notice) -> std::optional<std::string> {
        if (!notice.is_object() || !notice.contains("path") || !notice.at("path").is_string())
            return "Invalid distribution notice input.";
        const auto path = notice.at("path").as<std::string>();
        const auto name = json_access::value_or(notice, "displayName", std::string{});
        const bool explicit_name = !name.empty();
        const auto extension = std::filesystem::path(path).extension().string();
        std::string lowered = extension;
        std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const auto relative = std::filesystem::path(path);
        if (relative.is_absolute() || relative != relative.lexically_normal() || path.empty() ||
            path.find_first_of(":\\") != std::string::npos ||
            (lowered != ".md" && lowered != ".txt"))
            return "Invalid distribution notice path '" + path + "'.";
        const auto found = notices.find(path);
        if (found != notices.end() && found->second.second && explicit_name &&
            found->second.first != name)
            return "Conflicting distribution notice names for '" + path + "'.";
        if (found == notices.end() || (!found->second.second && explicit_name))
            notices[path] = {name, explicit_name};
        return std::nullopt;
    };
    const auto& settings = project.at("settings");
    if (settings.contains("distributionNotices") && settings.at("distributionNotices").is_array())
        for (const auto& notice : settings.at("distributionNotices").array_range())
            if (auto error = add(notice))
                return error;
    if (project.contains("assets") && project.at("assets").is_object())
        for (const auto& [_, record] : project.at("assets").object_range()) {
            if (!record.contains("data") || !record.at("data").is_object())
                continue;
            const auto& asset = record.at("data");
            if (!asset.contains("attachments") || !asset.at("attachments").is_array())
                continue;
            for (const auto& attachment : asset.at("attachments").array_range()) {
                if (json_access::value_or(attachment, "purpose", std::string{}) !=
                    "distribution-notice")
                    continue;
                if (auto error = add(attachment))
                    return error;
            }
        }
    if (notices.size() > 512)
        return "Project distribution notices exceed the 512-entry runtime limit.";
    const auto canonical_root = std::filesystem::canonical(root);
    for (const auto& [relative, _] : notices) {
        const auto target = std::filesystem::weakly_canonical(root / relative);
        const auto contained = target.lexically_relative(canonical_root);
        if (contained.empty() || contained == "." || *contained.begin() == ".." ||
            !std::filesystem::is_regular_file(target))
            return "Distribution notice '" + relative + "' is missing, unsafe, or invalid UTF-8.";
        std::ifstream source(target, std::ios::binary | std::ios::ate);
        if (!source)
            return "Distribution notice '" + relative + "' is missing, unsafe, or invalid UTF-8.";
        const auto length = source.tellg();
        if (length <= 0 || length > 1024 * 1024)
            return "Distribution notice '" + relative +
                   "' is empty, too large, or contains prohibited controls.";
        source.seekg(0);
        std::string bytes(static_cast<std::size_t>(length), '\0');
        if (!source.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
            return "Distribution notice '" + relative + "' is missing, unsafe, or invalid UTF-8.";
        noveltea::authoring::count_validation_work<
            noveltea::authoring::WorkCounter::FileByteReads>();
        noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FileBytesRead>(
            bytes.size());
        bool prohibited_controls = false;
        if (!valid_notice_utf8(bytes, prohibited_controls))
            return "Distribution notice '" + relative + "' is missing, unsafe, or invalid UTF-8.";
        if (prohibited_controls)
            return "Distribution notice '" + relative +
                   "' is empty, too large, or contains prohibited controls.";
    }
    return std::nullopt;
}

// These projections describe inputs to the external stages, not semantic
// validation's whole-Project revision. Room labels and unrelated record
// properties deliberately do not participate.
Json portable_inputs(const Json& project)
{
    Json result = Json::object();
    const Json empty = Json::object();
    const auto& assets = project.contains("assets") ? project.at("assets") : empty;
    const auto& layouts = project.contains("layouts") ? project.at("layouts") : empty;
    const auto& materials = project.contains("materials") ? project.at("materials") : empty;
    result["notices"] =
        json_access::value_or(project.at("settings"), "distributionNotices", Json(Json::array()));
    result["assets"] = Json::object();
    for (const auto& [id, record] : assets.object_range()) {
        const auto& data = record.at("data");
        result["assets"][id] = Json::object(
            {{"source", json_access::value_or(data, "source", Json::null())},
             {"attachments", json_access::value_or(data, "attachments", Json(Json::array()))}});
        if (data.contains("modelDependencies"))
            result["assets"][id]["modelDependencies"] = data.at("modelDependencies");
    }
    result["layouts"] = Json::object();
    for (const auto& [id, record] : layouts.object_range())
        if (const auto& data = record.at("data");
            data.contains("dependencies") && data.at("dependencies").is_object())
            result["layouts"][id] =
                json_access::value_or(data.at("dependencies"), "scripts", Json(Json::array()));
    result["materials"] = Json::object();
    for (const auto& [id, record] : materials.object_range()) {
        const auto& data = record.at("data");
        if (data.contains("shader"))
            result["materials"][id] = data.at("shader");
    }
    return result;
}

// Windows change timestamps can fail to distinguish a rapid in-place write
// followed by a restored mtime. Use the file's synchronous USN when available;
// if the filesystem exposes no usable journal record, fall back to hashing at
// most the validated notice size (1 MiB). An unreadable or reparse-point notice
// can never be treated as an unchanged, reusable external stage.
#if defined(_WIN32)
std::string windows_notice_change_time(const std::filesystem::path& path)
{
    const HANDLE handle =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | FILE_READ_DATA,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return "unreadable";
    FILE_BASIC_INFO basic{};
    BY_HANDLE_FILE_INFORMATION identity{};
    const bool safe =
        GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)) != 0 &&
        GetFileInformationByHandle(handle, &identity) != 0 &&
        (identity.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ==
            0;
    if (!safe) {
        CloseHandle(handle);
        return "unreadable";
    }
#if !defined(__MINGW32__)
    alignas(USN_RECORD_V2) std::array<std::byte, 4096> buffer{};
    DWORD returned = 0;
    if (DeviceIoControl(handle, FSCTL_READ_FILE_USN_DATA, nullptr, 0, buffer.data(),
                        static_cast<DWORD>(buffer.size()), &returned, nullptr) &&
        returned >= offsetof(USN_RECORD_V2, FileName)) {
        const auto* record = reinterpret_cast<const USN_RECORD_V2*>(buffer.data());
        if (record->MajorVersion == 2 &&
            record->RecordLength >= offsetof(USN_RECORD_V2, FileName) &&
            record->RecordLength <= returned) {
            const auto fence = "usn:" + std::to_string(record->Usn) +
                               ":change:" + std::to_string(basic.ChangeTime.QuadPart);
            CloseHandle(handle);
            return fence;
        }
    }
#endif
    // Read through the same non-reparse handle; closing and reopening by path
    // here would introduce a replacement/symlink race into the fallback proof.
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle, &size) || size.QuadPart <= 0 || size.QuadPart > 1024 * 1024) {
        CloseHandle(handle);
        return "unreadable";
    }
    LARGE_INTEGER start{};
    std::string contents(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD bytes_read = 0;
    FILE_BASIC_INFO after{};
    LARGE_INTEGER after_size{};
    const bool stable =
        SetFilePointerEx(handle, start, nullptr, FILE_BEGIN) != 0 &&
        ReadFile(handle, contents.data(), static_cast<DWORD>(contents.size()), &bytes_read,
                 nullptr) != 0 &&
        bytes_read == contents.size() && GetFileSizeEx(handle, &after_size) != 0 &&
        after_size.QuadPart == size.QuadPart &&
        GetFileInformationByHandleEx(handle, FileBasicInfo, &after, sizeof(after)) != 0 &&
        after.ChangeTime.QuadPart == basic.ChangeTime.QuadPart;
    CloseHandle(handle);
    return stable ? "hash:" + noveltea::core::xxh3_128_revision(contents) : "unreadable";
}

Json windows_notice_fences(const Json& projection, const std::filesystem::path& root)
{
    Json fences = Json::object();
    const auto add = [&](const Json& notice) {
        if (!notice.is_object() || !notice.contains("path") || !notice.at("path").is_string())
            return;
        const auto relative = notice.at("path").as<std::string>();
        const auto path = std::filesystem::path(relative);
        if (!relative.empty() && !path.is_absolute() && path == path.lexically_normal() &&
            relative.find_first_of(":\\") == std::string::npos)
            fences[relative] = windows_notice_change_time(root / path);
    };
    for (const auto& notice : projection.at("settings").array_range())
        add(notice);
    for (const auto& [_, entries] : projection.at("assets").object_range())
        for (const auto& notice : entries.array_range())
            add(notice);
    return fences;
}
#endif

bool notice_fences_current(const Json& projection, const std::filesystem::path& root)
{
#if defined(_WIN32)
    if (!projection.contains("windowsChangeStamps") ||
        projection.at("windowsChangeStamps") != windows_notice_fences(projection, root))
        return false;
    for (const auto& [_, stamp] : projection.at("windowsChangeStamps").object_range())
        if (stamp == "unreadable")
            return false;
    return true;
#else
    (void)projection;
    (void)root;
    return true;
#endif
}

Json notice_inputs(const Json& project, const std::filesystem::path& root)
{
    Json result = Json::object();
    const Json empty = Json::object();
    const auto& assets = project.contains("assets") ? project.at("assets") : empty;
    result["settings"] =
        json_access::value_or(project.at("settings"), "distributionNotices", Json(Json::array()));
    result["assets"] = Json::object();
    for (const auto& [id, record] : assets.object_range()) {
        const auto& data = record.at("data");
        if (!data.contains("attachments") || !data.at("attachments").is_array())
            continue;
        for (const auto& attachment : data.at("attachments").array_range())
            if (attachment.is_object() &&
                json_access::value_or(attachment, "purpose", std::string{}) ==
                    "distribution-notice") {
                if (!result["assets"].contains(id))
                    result["assets"][id] = Json::array();
                result["assets"][id].push_back(attachment);
            }
    }
#if defined(_WIN32)
    result["windowsChangeStamps"] = windows_notice_fences(result, root);
#else
    (void)root;
#endif
    return result;
}

// An unobserved external input (such as an arbitrary referenced path outside
// the watched source families) is never sufficient proof for a resident hit.
std::optional<std::set<std::string>> observed_external_paths(const Json& paths,
                                                             const SourceRevisions* revisions)
{
    if (!revisions)
        return std::nullopt;
    std::set<std::string> watched;
    for (const auto& entry : paths.array_range()) {
        const auto path = entry.as<std::string>();
        // Tracked YAML has its own exact native semantic/source authority.
        // A Room YAML label edit must not revoke the external-input stage.
        if (path == "project.yaml" || path == "editor.yaml" || path == "traits.yaml" ||
            path == "typography.yaml" ||
            (path.starts_with("records/") && path.ends_with(".yaml")) ||
            (path.starts_with("i18n/") && path.ends_with(".yaml")))
            continue;
        if (!revisions->contains(path) || revisions->at(path) == "absent")
            return std::nullopt;
        watched.insert(path);
    }
    return watched;
}

// Derive text inputs from the native localization source-view resolver rather
// than rediscovering Lua, RML, or structured Project Message identities in the CLI.
void append_pattern_texts(const Json& pattern, const std::string& id, const std::string& path,
                          Json& messages)
{
    if (!pattern.is_object())
        return;
    if (json_access::value_or(pattern, "kind", std::string{}) == "text") {
        if (pattern.contains("text") && pattern.at("text").is_string())
            messages.push_back(Json::object(
                {{"messageId", id}, {"sourcePath", path}, {"text", pattern.at("text")}}));
    } else if (pattern.contains("cases") && pattern.at("cases").is_object()) {
        for (const auto& [_, value] : pattern.at("cases").object_range())
            append_pattern_texts(value, id, path, messages);
    }
}

Json effective_translation(const Json& localization, std::string locale, const std::string& id)
{
    std::set<std::string> visited;
    const auto source = json_access::value_or(localization, "sourceLocale", std::string{});
    const auto& locales = localization.at("locales");
    // Look up a locale's entries without copying the entire translation DOM
    // for each Message. This projection is read-only for the whole request.
    const Json empty_translations = Json::object();
    const Json& translations = localization.contains("translations")
                                   ? localization.at("translations")
                                   : empty_translations;
    while (!locale.empty() && locale != source && visited.insert(locale).second) {
        if (translations.contains(locale) && translations.at(locale).is_object() &&
            translations.at(locale).contains(id))
            return translations.at(locale).at(id);
        if (!locales.contains(locale))
            break;
        const auto& parent =
            json_access::value_or(locales.at(locale), "parentLocale", Json::null());
        locale = parent.is_string() ? parent.as<std::string>() : std::string{};
    }
    return nullptr;
}

FontCoverageProjection
native_font_coverage_projection(const NativeDownstreamValidationSource& source, const Json& project)
{
    trace_native_validation("native font inputs: entering");
    const auto& localization = project.at("localization");
    const auto& locales = localization.at("locales");
    FontCoverageProjection projection;
    if (locales.empty())
        return projection;
    const auto source_locale = localization.at("sourceLocale").as<std::string>();
    trace_native_validation("native font inputs: resolving source localization views");
    // The internal opt-in source view also covers the source locale; the public
    // localization view command continues to reject source-locale requests.
    const auto sources = source.localization_source_view(project);
    trace_native_validation("native font inputs: source views resolved");
    if (!json_access::value_or(sources, "ok", false) || !sources.contains("messages"))
        throw std::runtime_error(json_access::value_or(
            sources, "error",
            std::string("Native localization source projection is unavailable.")));
    // Locale names are rendered in the language selector even when the
    // authored Message inventory contains no text in that language. Keep the
    // native coverage projection aware of the runtime's deterministic autonyms.
    static const std::map<std::string, std::string> autonyms{
        {"ar", "العربية"},    {"de", "Deutsch"},    {"en", "English"},    {"es", "español"},
        {"fr", "français"},   {"he", "עברית"},      {"hi", "हिन्दी"},      {"it", "italiano"},
        {"ja", "日本語"},     {"ko", "한국어"},     {"nl", "Nederlands"}, {"pl", "polski"},
        {"pt", "português"},  {"ru", "русский"},    {"sv", "svenska"},    {"tr", "Türkçe"},
        {"uk", "українська"}, {"vi", "Tiếng Việt"}, {"zh", "中文"}};
    namespace core = noveltea::core;
    namespace typography_model = noveltea::core::compiled;
    // Only shaping inputs are needed here. Material applications are validated
    // by the Project's Material/graph stages and cannot affect glyph coverage.
    Json wire = json_access::value_or(project, "typography", Json(Json::object()));
    wire["fontFamilies"] = json_access::value_or(wire, "fontFamilies", Json(Json::object()));
    wire["styles"] = json_access::value_or(wire, "styles", Json(Json::object()));
    wire["fallbackFontStack"] =
        json_access::value_or(wire, "fallbackFontStack", Json(Json::array()));
    for (auto& member : wire["fontFamilies"].object_range()) {
        auto& family = member.value();
        family["syntheticStyles"] = json_access::value_or(family, "syntheticStyles", true);
        for (const auto* field : {"regular", "bold", "italic", "boldItalic"})
            if (family.contains(field))
                family[field] =
                    Json::object({{"kind", "asset"}, {"id", family.at(field).at("$ref").at("id")}});
    }
    for (auto& member : wire["styles"].object_range())
        member.value().erase("material");
    auto decoded =
        core::decode_compiled_typography(Json::object({{"typography", wire}}), "typography.yaml");
    if (!decoded)
        throw std::runtime_error("Cannot decode typography for font coverage.");
    const auto& typography = decoded.value();
    typography_model::Localization typed_localization{};
    typed_localization.source_locale = source_locale;
    typed_localization.default_locale = localization.at("defaultLocale").as<std::string>();
    for (const auto& [locale, definition] : locales.object_range()) {
        typography_model::LocaleDefinition typed{};
        typed.locale = locale;
        if (const auto parent = json_access::value_or(definition, "parentLocale", Json::null());
            parent.is_string())
            typed.parent_locale = parent.as<std::string>();
        const auto selected = json_access::value_or(definition, "fontStack", Json::null());
        if (selected.is_array())
            for (const auto& id : selected.array_range()) {
                auto parsed = core::FontFamilyId::create(id.as<std::string>());
                if (!parsed)
                    throw std::runtime_error("Invalid locale Font Family ID.");
                typed.font_stack.push_back(std::move(parsed).value());
            }
        else
            typed.font_stack = typography.fallback_font_stack;
        typed_localization.locales.push_back(std::move(typed));
    }
    static const Json empty_assets = Json::object();
    const auto& assets = project.contains("assets") && project.at("assets").is_object()
                             ? project.at("assets")
                             : empty_assets;
    std::map<std::string, std::string> asset_path_cache;
    const auto asset_path = [&](const core::AssetId& id) -> const std::string& {
        if (const auto cached = asset_path_cache.find(id.text()); cached != asset_path_cache.end())
            return cached->second;
        if (!assets.contains(id.text()))
            throw std::runtime_error("Unknown Font Asset: " + id.text());
        const auto& asset = assets.at(id.text()).at("data");
        if (json_access::value_or(asset, "kind", std::string{}) != "font")
            throw std::runtime_error("Font Family face must reference a font Asset: " + id.text());
        return asset_path_cache
            .emplace(id.text(), "project:/" + asset.at("source").at("path").as<std::string>())
            .first->second;
    };
    const Json empty_formats = Json::object();
    const auto& usage_formats =
        sources.contains("usageFormats") && sources.at("usageFormats").is_object()
            ? sources.at("usageFormats")
            : empty_formats;
    const bool has_active_text =
        std::ranges::any_of(usage_formats.object_range(), [](const auto& member) {
            const auto& format = member.value();
            return format.is_object() &&
                   json_access::value_or(format, "markup", std::string{}) == "active-text";
        });

    // Pre-extract locale-independent message metadata and usages once across all locales.
    struct UsageSpec {
        std::string source_path;
        bool is_active_text = false;
        bool static_text = false;
        std::optional<core::TextStyleId> style_id;
        std::vector<core::TextStyleId> allowed_styles;
    };
    struct MessageSourceSpec {
        std::string id;
        bool named = false;
        std::string source_text;
        const Json* source_pattern = nullptr;
        std::vector<UsageSpec> usages;
    };
    const Json empty_messages = Json::object();
    const auto& named_messages =
        localization.contains("messages") && localization.at("messages").is_object()
            ? localization.at("messages")
            : empty_messages;
    std::vector<MessageSourceSpec> source_specs;
    source_specs.reserve(sources.at("messages").size());
    for (const auto& view : sources.at("messages").array_range()) {
        MessageSourceSpec spec;
        spec.id = view.at("id").as<std::string>();
        spec.named = json_access::value_or(view, "kind", std::string{}) == "named";
        spec.source_text = view.at("source").as<std::string>();
        if (spec.named && named_messages.contains(spec.id)) {
            const auto& source_entry = named_messages.at(spec.id);
            if (source_entry.contains("pattern"))
                spec.source_pattern = &source_entry.at("pattern");
        }
        std::vector<std::string> usage_paths;
        if (view.contains("usages") && view.at("usages").is_array() && !view.at("usages").empty()) {
            usage_paths.reserve(view.at("usages").size());
            for (const auto& usage : view.at("usages").array_range())
                usage_paths.push_back(usage.as<std::string>());
        } else {
            usage_paths.push_back("/localization/messages/" + spec.id + "/source");
        }
        spec.usages.reserve(usage_paths.size());
        for (auto& source_path : usage_paths) {
            UsageSpec usage;
            usage.source_path = std::move(source_path);
            if (const auto fmt_it = json_access::member(usage_formats, usage.source_path);
                fmt_it != nullptr && fmt_it->is_object()) {
                const auto& format = *fmt_it;
                usage.is_active_text =
                    json_access::value_or(format, "markup", std::string{}) == "active-text";
                usage.static_text = json_access::value_or(format, "staticText", false);
                if (format.contains("allowedStyles")) {
                    std::set<std::string> sorted_styles;
                    for (const auto& style : format.at("allowedStyles").array_range())
                        sorted_styles.insert(style.as<std::string>());
                    usage.allowed_styles.reserve(sorted_styles.size());
                    for (const auto& style : sorted_styles) {
                        auto parsed = core::TextStyleId::create(style);
                        if (!parsed)
                            throw std::runtime_error("Invalid Text Style ID.");
                        usage.allowed_styles.push_back(std::move(parsed).value());
                    }
                } else if (format.contains("style") && format.at("style").is_string()) {
                    auto parsed = core::TextStyleId::create(format.at("style").as<std::string>());
                    if (!parsed)
                        throw std::runtime_error("Invalid Text Style ID.");
                    usage.style_id = std::move(parsed).value();
                }
            }
            spec.usages.push_back(std::move(usage));
        }
        source_specs.push_back(std::move(spec));
    }

    // Share ActiveText BBCode parsing across locales whenever text and parse options match.
    using RichTextKey = std::tuple<std::string, bool, unsigned>;
    std::map<RichTextKey, core::RichTextDocument> rich_text_cache;
    const auto parse_rich_cached =
        [&](const std::string& text, bool static_text,
            unsigned default_font_size) -> const core::RichTextDocument& {
        RichTextKey key{text, static_text, default_font_size};
        if (const auto found = rich_text_cache.find(key); found != rich_text_cache.end())
            return found->second;
        core::RichTextParseOptions options;
        options.static_text = static_text;
        options.default_style.font_size = default_font_size;
        return rich_text_cache.emplace(std::move(key), core::parse_rich_text(text, options))
            .first->second;
    };

    const auto append_pattern_strings = [&](const auto& self, const Json& pattern,
                                            std::vector<std::string>& texts) -> void {
        if (!pattern.is_object())
            return;
        if (json_access::value_or(pattern, "kind", std::string{}) == "text") {
            if (pattern.contains("text") && pattern.at("text").is_string())
                texts.push_back(pattern.at("text").as<std::string>());
        } else if (pattern.contains("cases") && pattern.at("cases").is_object()) {
            for (const auto& [_, value] : pattern.at("cases").object_range())
                self(self, value, texts);
        }
    };

    projection.locales.reserve(typed_localization.locales.size());
    for (const auto& locale_definition : typed_localization.locales) {
        const auto& locale = locale_definition.locale;
        const auto& definition = locales.at(locale);
        trace_native_validation("native font inputs: projecting locale");
        const auto default_style = typography_model::resolve_typography(
            typography, typed_localization, locale, std::nullopt);
        if (!default_style)
            throw std::runtime_error(default_style.error().front().message);

        FontCoverageLocaleInput locale_input;
        locale_input.locale = locale;
        locale_input.supported = json_access::value_or(definition, "supported", false);
        locale_input.has_active_text = has_active_text;

        std::set<std::string> distinct_fonts{std::string(noveltea::kSystemFontAsset)};
        std::map<std::pair<std::string, unsigned>, std::uint32_t> stack_index_cache;
        const auto build_stack = [&](const std::string& alias, unsigned style_bits) {
            std::vector<std::string> fonts;
            fonts.reserve(1 + locale_definition.font_stack.size());
            const auto append = [&](const std::string& family_id) {
                if (family_id == "sys") {
                    fonts.emplace_back(noveltea::kSystemFontAsset);
                    return;
                }
                auto id = core::FontFamilyId::create(family_id);
                if (!id)
                    throw std::runtime_error("Invalid Font Family ID: " + family_id);
                if (const auto found = typography.font_families.find(id.value());
                    found != typography.font_families.end()) {
                    const auto face = typography_model::select_typography_face(
                        found->second, (style_bits & core::FontBold) != 0,
                        (style_bits & core::FontItalic) != 0);
                    const auto& resolved_path = asset_path(face.asset);
                    fonts.push_back(resolved_path);
                    distinct_fonts.insert(resolved_path);
                } else {
                    throw std::runtime_error("Unknown Font Family: " + family_id);
                }
            };
            append(alias);
            for (const auto& id : locale_definition.font_stack)
                append(id.text());
            return fonts;
        };
        const auto stack_index_for = [&](const std::string& alias,
                                         unsigned style_bits) -> std::uint32_t {
            const std::pair<std::string, unsigned> key{alias, style_bits};
            if (const auto found = stack_index_cache.find(key); found != stack_index_cache.end())
                return found->second;
            const auto index = static_cast<std::uint32_t>(locale_input.font_stacks.size());
            locale_input.font_stacks.push_back(build_stack(alias, style_bits));
            stack_index_cache.emplace(key, index);
            return index;
        };
        locale_input.default_fonts =
            build_stack(default_style.value().font_family.text(), core::FontRegular);

        // Memoize resolved typography and style specs per locale.
        std::map<std::string, std::optional<typography_model::ResolvedTypography>>
            resolved_style_cache;
        const auto resolve_style_cached =
            [&](const std::optional<core::TextStyleId>& style_id,
                bool throw_on_error) -> const typography_model::ResolvedTypography* {
            if (!style_id)
                return &default_style.value();
            const auto& key = style_id->text();
            auto found = resolved_style_cache.find(key);
            if (found == resolved_style_cache.end()) {
                const auto resolved = typography_model::resolve_typography(
                    typography, typed_localization, locale, style_id);
                if (!resolved) {
                    if (throw_on_error)
                        throw std::runtime_error(resolved.error().front().message);
                    found = resolved_style_cache.emplace(key, std::nullopt).first;
                } else {
                    found = resolved_style_cache.emplace(key, resolved.value()).first;
                }
            }
            return found->second ? &*found->second : nullptr;
        };

        using StyleCacheKey = std::tuple<std::string, unsigned, double, double, double,
                                         std::map<std::string, std::uint32_t>, bool, std::string>;
        std::map<StyleCacheKey, std::uint32_t> style_index_cache;
        const auto style_index_for = [&](const std::string& alias, unsigned bits, double size,
                                         const typography_model::ResolvedTypography& run_style,
                                         const std::string& text_style_name) -> std::uint32_t {
            StyleCacheKey key{alias,
                              bits,
                              size,
                              run_style.line_height,
                              run_style.letter_spacing,
                              run_style.open_type_features,
                              run_style.synthetic_styles,
                              text_style_name};
            if (const auto found = style_index_cache.find(key); found != style_index_cache.end())
                return found->second;
            FontCoverageStyleSpec spec;
            spec.font_size = size;
            spec.letter_spacing = run_style.letter_spacing;
            spec.open_type_features = run_style.open_type_features;
            spec.text_style = text_style_name;
            spec.style_signature =
                json_access::dump(Json::object({{"family", alias},
                                                {"fontStyle", bits},
                                                {"size", size},
                                                {"lineHeight", run_style.line_height},
                                                {"letterSpacing", run_style.letter_spacing},
                                                {"openTypeFeatures", run_style.open_type_features},
                                                {"syntheticStyles", run_style.synthetic_styles}}));
            spec.explicit_typography = true;
            const auto index = static_cast<std::uint32_t>(locale_input.styles.size());
            locale_input.styles.push_back(std::move(spec));
            style_index_cache.emplace(std::move(key), index);
            return index;
        };

        const auto project_use = [&](const std::string& message_id, const std::string& source_path,
                                     const std::string& text, bool is_active_text, bool static_text,
                                     const std::optional<core::TextStyleId>& style_id) {
            const auto* style_ptr = resolve_style_cached(style_id, true);
            const auto& style = *style_ptr;
            const std::string text_style_name = style_id ? style_id->text() : std::string{};
            const auto append_run = [&](std::string run_text, const std::string& alias,
                                        unsigned bits, double size,
                                        const typography_model::ResolvedTypography& run_style) {
                if (run_text.empty())
                    return;
                // Invalid inline font references are Compiled Project findings,
                // not operational font failures. Continue checking other runs.
                const auto family = core::FontFamilyId::create(alias);
                if (alias != "sys" &&
                    (!family || !typography.font_families.contains(family.value())))
                    return;
                locale_input.messages.push_back(FontCoverageMessageUse{
                    .message_id = message_id,
                    .source_path = source_path,
                    .text = std::move(run_text),
                    .font_stack_index = stack_index_for(alias, bits),
                    .style_index = style_index_for(alias, bits, size, run_style, text_style_name),
                });
            };
            if (!is_active_text) {
                append_run(text, style.font_family.text(), core::FontRegular, style.size, style);
                return;
            }
            // Use the same BBCode grammar as the runtime, including real bold/italic faces.
            const auto& rich =
                parse_rich_cached(text, static_text, static_cast<unsigned>(style.size));
            for (const auto& run : rich.runs) {
                if (run.icon)
                    continue;
                if (!run.style.style_id.empty()) {
                    const auto id = core::TextStyleId::create(run.style.style_id);
                    if (!id)
                        continue;
                    const auto* inline_style = resolve_style_cached(id.value(), false);
                    if (!inline_style)
                        continue;
                    append_run(run.text,
                               run.style.font_alias.empty() ? inline_style->font_family.text()
                                                            : run.style.font_alias,
                               run.style.font_style,
                               run.style.explicit_size ? run.style.font_size : inline_style->size,
                               *inline_style);
                } else {
                    append_run(run.text,
                               run.style.font_alias.empty() ? style.font_family.text()
                                                            : run.style.font_alias,
                               run.style.font_style,
                               run.style.explicit_size ? run.style.font_size : style.size, style);
                }
            }
        };

        std::vector<std::string> effective_texts;
        for (const auto& spec : source_specs) {
            const auto target = effective_translation(localization, locale, spec.id);
            const bool translated =
                target.is_object() && !json_access::value_or(target, "useSource", false);
            const std::string text = translated
                                         ? json_access::value_or(target, "text", std::string{})
                                         : spec.source_text;
            const Json* pattern = nullptr;
            if (translated && target.contains("pattern"))
                pattern = &target.at("pattern");
            else if (!translated)
                pattern = spec.source_pattern;
            effective_texts.clear();
            effective_texts.push_back(text);
            if (pattern)
                append_pattern_strings(append_pattern_strings, *pattern, effective_texts);
            for (const auto& usage : spec.usages) {
                for (const auto& candidate_text : effective_texts) {
                    if (!usage.allowed_styles.empty()) {
                        for (const auto& allowed_style : usage.allowed_styles)
                            project_use(spec.id, usage.source_path, candidate_text,
                                        usage.is_active_text, usage.static_text, allowed_style);
                    } else {
                        project_use(spec.id, usage.source_path, candidate_text,
                                    usage.is_active_text, usage.static_text, usage.style_id);
                    }
                }
            }
        }

        auto language = locale.substr(0, locale.find('-'));
        std::transform(language.begin(), language.end(), language.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const auto native_name = autonyms.contains(language) ? autonyms.at(language) : locale;
        locale_input.messages.push_back(FontCoverageMessageUse{
            .message_id = "locale-name:" + locale,
            .source_path = "/localization/locales/" + locale + "/displayName",
            .text = native_name});
        if (definition.contains("displayName") && definition.at("displayName").is_string() &&
            definition.at("displayName") != native_name)
            locale_input.messages.push_back(FontCoverageMessageUse{
                .message_id = "locale-display-name:" + locale,
                .source_path = "/localization/locales/" + locale + "/displayName",
                .text = definition.at("displayName").as<std::string>()});
        locale_input.font_sources.assign(distinct_fonts.begin(), distinct_fonts.end());
        locale_input.locale_fingerprint = compute_font_coverage_locale_fingerprint(locale_input);
        projection.locales.push_back(std::move(locale_input));
    }
    return projection;
}

namespace {
Json drop_mask_inputs(const Json& project)
{
    Json inputs = Json::object();
    for (const auto* field : {"stages", "compositions", "assets"})
        if (project.contains(field))
            inputs[field] = project.at(field);
    if (project.contains("localization"))
        inputs["localization"] =
            Json::object({{"assets", json_access::value_or(project.at("localization"), "assets",
                                                           Json(Json::object()))}});
    return inputs;
}

Json downstream_diagnostics(const Json& result, bool compiled_eligible,
                            const NativeDownstreamValidationSource& source)
{
    Json diagnostics = Json::array();
    const auto add = [&](std::string code, std::string path, std::string message,
                         std::string severity = "error") {
        diagnostics.push_back(Json::object({{"code", std::move(code)},
                                            {"path", std::move(path)},
                                            {"severity", std::move(severity)},
                                            {"message", std::move(message)}}));
    };
    const auto append = [&](std::string_view field) {
        for (const auto findings = json_access::value_or(result, field, Json(Json::array()));
             const auto& finding : findings.array_range())
            diagnostics.push_back(finding);
    };
    if (result.contains("portableFailure"))
        add("source.portable", "/", result.at("portableFailure").as<std::string>());
    if (!compiled_eligible)
        add("COMPILER_ENTRYPOINT_REQUIRED", "/entrypoint",
            "A Room, Scene, or Dialogue entrypoint is required for compiled gameplay.");
    append("spatialDiagnostics");
    if (result.contains("noticeValidationFailure"))
        add("authoring.distribution-notice.invalid", "/settings/distributionNotices",
            result.at("noticeValidationFailure").as<std::string>());
    append("dropMaskDiagnostics");
    append("modelDiagnostics");
    const auto& coverage = result.at("fontCoverageResult");
    for (const auto values = json_access::value_or(coverage, "diagnostics", Json(Json::array()));
         const auto& item : values.array_range()) {
        std::string stack;
        for (const auto values = json_access::value_or(item, "fontStack", Json(Json::array()));
             const auto& font : values.array_range()) {
            if (!stack.empty())
                stack += ", ";
            stack += font.as<std::string>();
        }
        add(json_access::value_or(item, "code", std::string("localization.font_coverage")),
            json_access::value_or(item, "path", std::string("/localization")),
            json_access::value_or(item, "message", std::string{}) +
                " Message: " + json_access::value_or(item, "messageId", std::string{}) +
                ". Effective stack: " + stack + ".",
            json_access::value_or(item, "severity", std::string("error")));
    }
    if (!json_access::value_or(coverage, "ok", false) ||
        !json_access::value_or(coverage, "success", false))
        add("native.localization.font_coverage", "/localization",
            json_access::value_or(coverage, "error",
                                  std::string("Font coverage validation failed.")));
    if (result.contains("materialCompilerResult")) {
        const auto& compiled = result.at("materialCompilerResult");
        bool shader_error = false;
        for (const auto values =
                 json_access::value_or(compiled, "diagnostics", Json(Json::array()));
             const auto& item : values.array_range()) {
            const auto severity = json_access::value_or(item, "severity", std::string("error"));
            shader_error = shader_error || severity == "error";
            add("native.shader." + json_access::value_or(item, "code", std::string("compile")),
                json_access::value_or(
                    item, "path",
                    json_access::value_or(item, "sourcePath", std::string("/materials"))),
                json_access::value_or(item, "message", std::string{}), severity);
            // The saved compiler reports physical paths; the working compiler
            // reports virtual identities. Both publish the same canonical
            // Project source, retaining genuine compiler coordinates only.
            auto path = json_access::value_or(item, "sourcePath", std::string{});
            if (path.starts_with("project:/"))
                path.erase(0, 9);
            else {
                const auto physical =
                    std::filesystem::path(std::u8string(path.begin(), path.end()));
                if (physical.is_absolute()) {
                    const auto relative =
                        physical.lexically_relative(source.root).generic_u8string();
                    path.assign(relative.begin(), relative.end());
                }
            }
            auto& finding = diagnostics.at(diagnostics.size() - 1);
            const auto relative = std::filesystem::path(std::u8string(path.begin(), path.end()));
            if (path.starts_with("shaders/") && relative == relative.lexically_normal()) {
                finding["sourcePath"] = "project:/" + path;
                finding["path"] = "/" + path;
                if (item.contains("line"))
                    finding["line"] = item.at("line");
                if (item.contains("column"))
                    finding["column"] = item.at("column");
            } else {
                finding["path"] = "/shaders";
            }
            auto message = finding.at("message").as<std::string>();
            const auto encoded_root = source.root.generic_u8string();
            const auto root = std::string(encoded_root.begin(), encoded_root.end()) + "/";
            for (std::size_t at = 0; (at = message.find(root, at)) != std::string::npos;) {
                message.replace(at, root.size(), "project:/");
                at += 9;
            }
            finding["message"] = std::move(message);
        }
        if ((!json_access::value_or(compiled, "ok", false) ||
             !json_access::value_or(compiled, "success", false)) &&
            !shader_error)
            add("native.shader.compile", "/shaders",
                json_access::value_or(compiled, "error",
                                      std::string("Shader compilation failed.")));
        append("materialReflectionDiagnostics");
    }
    return diagnostics;
}
} // namespace

bool validate_native_downstream(NativeDownstreamValidationCache& state,
                                const NativeDownstreamValidationSource& source,
                                const NativeDownstreamValidationOptions& options, Json& result,
                                authoring::ValidationWorkCounters& work_counts,
                                Json& physical_stages)
{
    const auto& root = source.root;
    const auto& semantic_work = options.semantic_work;
    const auto check = [&] {
        if (options.checkpoint)
            options.checkpoint();
    };
    check();
    const bool external_stages = options.include_external_stages || options.full_validation;
    if (!source.revisions())
        return false;
    // A certified unchanged semantic generation, or a presentation-only
    // Room/Map update whose global contribution was reused, cannot modify
    // these downstream input projections. Reuse the *resident* proofs
    // rather than reassembling/serializing the entire Project. The watcher
    // separately revokes portable/notice paths changed outside semantics.
    const bool unchanged_semantics =
        semantic_work.rechecked_records == 0 && semantic_work.rechecked_contributions == 0 &&
        semantic_work.reference_indexed_records == 0 && semantic_work.localization_rebuilds == 0 &&
        semantic_work.global_stage_executions == 0;
    const bool presentation_only =
        semantic_work.rechecked_records != 0 && semantic_work.global_stage_reuses == 1 &&
        semantic_work.global_stage_executions == 0 && semantic_work.localization_rebuilds == 0;
    // Idle saved validation can consume a mutation before the foreground
    // semantic counters are measured. Prove the external projections against
    // their own generation, not the most recently assembled Project.
    const auto current_projection_sources = complete_project_source_revisions(source.revisions());
    const bool exact_projection = state.external_projection_sources == current_projection_sources;
    const bool label_projection = !exact_projection && [&] {
        if (state.external_projection_sources.size() != current_projection_sources.size())
            return false;
        for (const auto& [path, revision] : current_projection_sources) {
            const auto prior = state.external_projection_sources.find(path);
            if (prior == state.external_projection_sources.end())
                return false;
            if (prior->second == revision)
                continue;
            const auto proof = state.external_projection_label_independent_records.find(path);
            if (proof == state.external_projection_label_independent_records.end())
                return false;
            const auto current = source.label_independent_record(path, revision);
            if (!current || *current != proof->second)
                return false;
        }
        return true;
    }();
    const bool projection_current = exact_projection || label_projection;
    const bool retain_stage_projections =
        (unchanged_semantics || presentation_only) && source.revisions() && projection_current &&
        state.portable_check && state.notice_check && state.font_inputs && state.material_records &&
        state.material_assets;
    // A resident may have retained the certified external projections
    // after a presentation-only Room edit while retiring its complete
    // YAML Project assembly. A subsequent Lua/RML/RCSS byte edit needs a
    // source recheck, not reconstruction of every unrelated YAML record.
    // Reuse only when the semantic/global generation is unchanged, the
    // complete watched portable membership is known, and the notice,
    // font and Material projections remain independently certified.
    bool incremental_text_restored = false;
    if (external_stages && !options.readmitted && !retain_stage_projections && projection_current &&
        !state.complete_project && state.portable_check && state.notice_check &&
        state.font_inputs && state.material_records && state.material_assets &&
        semantic_work.rechecked_records == 0 && semantic_work.global_stage_executions == 0 &&
        semantic_work.localization_rebuilds == 0 && semantic_work.global_stage_reuses == 1 &&
        source.watcher_proven()) {
        const auto* revisions = source.revisions();
        if (revisions && state.notice_check->matches(revisions)) {
            const auto changes = state.portable_check->portable_changed_paths(revisions);
            if (changes && !changes->empty() &&
                std::all_of(changes->begin(), changes->end(), [](const std::string& path) {
                    return path.ends_with(".lua") || path.ends_with(".rml") ||
                           path.ends_with(".rcss");
                })) {
                const auto rechecked = [&] {
                    ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                                           "portableIncrementalValidation");
                    return source.recheck_portable_sources(*changes);
                }();
                if (json_access::value_or(rechecked, "ok", false)) {
                    for (const auto& path : *changes)
                        state.portable_check->source_revisions[path] = revisions->at(path);
                    incremental_text_restored = restore_stages(state, source, {}, result, true,
                                                               options.emit_font_coverage_inputs);
                    if (incremental_text_restored) {
                        result["work"]["portableSourceReuses"] = 0;
                        result["work"]["portableSourceIncrementalRechecks"] = changes->size();
                    }
                }
            }
        }
    }
    // A failed watcher epoch is not a license to re-admit external stage
    // results from an older disk ledger, even if the resulting path set
    // happens to match again (e.g. create, rename, then remove workflow).
    // Rebuild against the freshly certified physical generation instead.
    if (external_stages &&
        (options.readmitted ||
         (!incremental_text_restored &&
          !restore_stages(state, source, options.saved_stage_ledger, result,
                          retain_stage_projections, options.emit_font_coverage_inputs)))) {
        // No record source or global/localization generation changed: the
        // previously assembled YAML Project remains authoritative. The
        // physical source generation and independent external stages are
        // still checked below. In particular, a changed Lua/RML/RCSS file
        // must *not* inherit its previous portable source proof.
        const bool reuse_complete = state.complete_project &&
                                    state.complete_project_sources == current_projection_sources &&
                                    semantic_work.rechecked_records == 0 &&
                                    semantic_work.localization_rebuilds == 0 && source.revisions();
        if (!reuse_complete) {
            state.complete_project = source.prepare_complete_project(result);
            state.complete_project_sources = complete_project_source_revisions(source.revisions());
            state.complete_project_compiler_sources =
                compiled_semantic_source_revisions(source.revisions());
        }
        result["work"]["completeProjectInputReuses"] = reuse_complete ? 1 : 0;
        const auto& admitted = *state.complete_project;
        const auto portable_key = [&] {
            ScopedPhysicalValidationStage physical(work_counts, physical_stages, "portableInputs");
            noveltea::authoring::ScopedValidationStageTime<
                noveltea::authoring::WorkCounter::PortableInputPreparationMicros>
                timed;
            return portable_inputs(admitted);
        }();
        const bool portable_reuse = state.portable_check &&
                                    state.portable_check->matches_portable(source.revisions()) &&
                                    state.portable_check->inputs == portable_key;
        result["work"]["portableSourceReuses"] = portable_reuse ? 1 : 0;
        bool portable_incremental = false;
        if (!portable_reuse && state.portable_check &&
            state.portable_check->inputs == portable_key && source.watcher_proven()) {
            const auto* revisions = source.revisions();
            const auto changes = state.portable_check->portable_changed_paths(revisions);
            if (changes && !changes->empty()) {
                const auto rechecked = [&] {
                    ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                                           "portableIncrementalValidation");
                    return source.recheck_portable_sources(*changes);
                }();
                if (json_access::value_or(rechecked, "ok", false)) {
                    for (const auto& path : *changes)
                        state.portable_check->source_revisions[path] = revisions->at(path);
                    portable_incremental = true;
                    result["work"]["portableSourceIncrementalRechecks"] = changes->size();
                }
            }
        }
        if (!portable_reuse && !portable_incremental) {
            state.portable_check.reset();
            noveltea::authoring::count_validation_work<
                noveltea::authoring::WorkCounter::PortableSourceChecks>();
            const auto portable = [&] {
                ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                                       "portableValidation");
                noveltea::authoring::ScopedValidationStageTime<
                    noveltea::authoring::WorkCounter::PortableSourceValidationMicros>
                    timed;
                return source.check_portable_sources(admitted);
            }();
            if (!json_access::value_or(portable, "ok", false)) {
                result["portableFailure"] = json_access::value_or(
                    portable, "error", std::string("Native Project source preparation failed."));
            } else {
                // Persist only the paths backed by this source authority's
                // exact bytes. The next observation revokes changed paths;
                // hosts without a reliable watcher fully scan before reuse.
                const auto* current = source.revisions();
                if (!current)
                    return false;
                if (const auto watched =
                        observed_external_paths(portable.at("sourcePaths"), current))
                    state.portable_check = capture_external_check(portable_key, *watched, *current);
            }
        }
        const auto notice_key = [&] {
            ScopedPhysicalValidationStage physical(work_counts, physical_stages, "noticeInputs");
            noveltea::authoring::ScopedValidationStageTime<
                noveltea::authoring::WorkCounter::NoticeInputPreparationMicros>
                timed;
            return notice_inputs(admitted, root);
        }();
        const bool notice_reuse = state.notice_check &&
                                  state.notice_check->matches(source.revisions()) &&
                                  notice_fences_current(state.notice_check->inputs, root) &&
                                  state.notice_check->inputs == notice_key;
        result["work"]["noticeValidationReuses"] = notice_reuse ? 1 : 0;
        if (!notice_reuse) {
            state.notice_check.reset();
            result["work"]["noticeValidationRuns"] = 1;
            const auto notice_error = [&] {
                ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                                       "noticeValidation");
                noveltea::authoring::ScopedValidationStageTime<
                    noveltea::authoring::WorkCounter::NoticeValidationMicros>
                    timed;
                return native_distribution_notice_error(root, admitted);
            }();
            if (notice_error) {
                result["noticeValidationFailure"] = *notice_error;
            } else {
                Json paths = Json::array();
                for (const auto& notice : notice_key.at("settings").array_range())
                    paths.push_back(notice.at("path"));
                for (const auto& [_, entries] : notice_key.at("assets").object_range())
                    for (const auto& notice : entries.array_range())
                        paths.push_back(notice.at("path"));
                const auto* current = source.revisions();
                if (!current)
                    return false;
                if (const auto watched = observed_external_paths(paths, current))
                    state.notice_check = capture_external_check(notice_key, *watched, *current);
            }
        } else {
            result["work"]["noticeValidationRuns"] = 0;
        }
        {
            ScopedPhysicalValidationStage font_physical(work_counts, physical_stages, "fonts");
            const auto work = semantic_work;
            // Only an unchanged validated generation or the independently
            // certified Room/Map presentation-only path can reuse the exact
            // effective Message/translation source projection. Other changes
            // must rebuild it; font face bytes are proved separately below.
            const bool retain_inputs =
                state.font_inputs &&
                (options.working_font_inputs_unchanged ||
                 (work.localization_rebuilds == 0 && projection_current &&
                  (options.font_independent_source_change ||
                   (work.global_stage_executions == 0 &&
                    (work.global_stage_reuses == 1 ||
                     (work.rechecked_records == 0 && work.rechecked_contributions == 0 &&
                      work.reference_indexed_records == 0))))));
            if (retain_inputs) {
                if (options.emit_font_coverage_inputs) {
                    if (!state.font_inputs->materialized)
                        state.font_inputs = std::make_shared<const FontCoverageProjection>(
                            native_font_coverage_projection(source, admitted));
                    result["fontCoverageInputs"] =
                        font_coverage_projection_to_json(*state.font_inputs);
                }
                result["work"]["fontInputReuses"] = 1;
                state.stage_text_projection_sources =
                    stage_text_projection_revisions(source.revisions());
            } else {
                noveltea::authoring::count_validation_work<
                    noveltea::authoring::WorkCounter::FontPreparations>();
                state.font_inputs = std::make_shared<const FontCoverageProjection>(
                    native_font_coverage_projection(source, admitted));
                if (options.emit_font_coverage_inputs)
                    result["fontCoverageInputs"] =
                        font_coverage_projection_to_json(*state.font_inputs);
                state.stage_text_projection_sources =
                    stage_text_projection_revisions(source.revisions());
                result["work"]["fontInputReuses"] = 0;
            }
            // Font shaping is executed in this same serialized resident owner,
            // not anew in every short-lived public CLI client. The canonical
            // font tool retains exact byte proofs only within this watched
            // source authority; the public boundary still fences that epoch.
        }
        ScopedPhysicalValidationStage material_physical(work_counts, physical_stages,
                                                        "materialsAndShaders");
        const auto current_material_sources = material_source_revisions(source.revisions());
        if (state.material_records && state.material_assets &&
            state.material_sources == current_material_sources) {
            result["work"]["materialInputReuses"] = 1;
            result["materialCompilerPrograms"] = state.material_programs;
            result["materialEffectiveInputs"] = state.material_effective;
        } else {
            static const Json empty_object = Json::object();
            const Json& materials =
                admitted.contains("materials") ? admitted.at("materials") : empty_object;
            const Json& assets = admitted.contains("assets") ? admitted.at("assets") : empty_object;
            const bool same_assets = state.material_assets && *state.material_assets == assets;
            // The clean Project snapshot owns the canonical authored inputs.
            // Explorer labels/descriptions do not affect a Material's shader
            // request, but its base Material is a transitive dependency.
            const auto material_shader_fields_equal = [](const Json& left, const Json& right) {
                if (!left.is_object() || !right.is_object())
                    return left == right;
                std::size_t left_count = 0;
                for (const auto& [key, val] : left.object_range()) {
                    if (key == "label" || key == "description")
                        continue;
                    ++left_count;
                    const auto found = json_access::member(right, key);
                    if (!found || *found != val)
                        return false;
                }
                std::size_t right_count = 0;
                for (const auto& [key, _] : right.object_range())
                    if (key != "label" && key != "description")
                        ++right_count;
                return left_count == right_count;
            };
            std::set<std::string> changed_materials;
            for (const auto& [id, authored] : materials.object_range())
                if (!same_assets || !state.material_records ||
                    !state.material_records->contains(id) ||
                    !material_shader_fields_equal(state.material_records->at(id), authored) ||
                    !state.material_effective.contains(id))
                    changed_materials.insert(id);
            // If a base is modified, its inheritors must resolve their
            // effective inputs again, even if their own YAML is unchanged.
            bool expanded;
            do {
                expanded = false;
                for (const auto& [id, authored] : materials.object_range()) {
                    if (changed_materials.contains(id) || !authored.is_object())
                        continue;
                    const auto data_it = json_access::member(authored, "data");
                    if (!data_it || !data_it->is_object())
                        continue;
                    const auto base_it = json_access::member(*data_it, "base");
                    if (!base_it || !base_it->is_object() ||
                        json_access::value_or(*base_it, "kind", std::string{}) != "material")
                        continue;
                    // Normalized native references are {$ref: {id: ...}},
                    // unlike the shorthand stored in authored YAML.
                    const auto ref_it = json_access::member(*base_it, "material");
                    if (!ref_it || !ref_it->is_object())
                        continue;
                    const auto target_it = json_access::member(*ref_it, "$ref");
                    if (target_it != nullptr && target_it->is_object() &&
                        changed_materials.contains(
                            json_access::value_or(*target_it, "id", std::string{})))
                        expanded = changed_materials.insert(id).second || expanded;
                }
            } while (expanded);

            // Retain the old verified results only for unchanged owners.
            // Stage the replacement locally so failures never leave a half-
            // updated resident Material cache.
            Json material_programs = Json::object();
            Json material_effective = Json::object();
            result["work"]["materialInputReuses"] = changed_materials.empty() ? 1 : 0;
            for (const auto& [id, _] : materials.object_range()) {
                if (!changed_materials.contains(id)) {
                    material_effective[id] = state.material_effective.at(id);
                    if (state.material_programs.contains(id))
                        material_programs[id] = state.material_programs.at(id);
                    continue;
                }
                {
                    noveltea::authoring::count_validation_work<
                        noveltea::authoring::WorkCounter::MaterialShaderPreparations>();
                    const auto resolved = source.material_effective(id);
                    if (!resolved)
                        throw std::runtime_error("Native validated Material resolution failed: " +
                                                 id);
                    const auto effective_material = json_access::parse(*resolved).value();
                    material_effective[id] = effective_material;
                    // The effective Material has already been resolved,
                    // including inheritance and physical shader inputs.
                    // Do not resolve it a second time for compiler requests.
                    const auto compiler_request =
                        noveltea::authoring::material_shader_program_request(id, *resolved);
                    if (!compiler_request.empty()) {
                        const auto programs =
                            json_access::parse(compiler_request).value().at("programs");
                        if (!programs.empty())
                            material_programs[id] = programs;
                    }
                    // Public validate certifies preset programs too; unlike
                    // regular runtime lowering, it cannot trust preset binaries
                    // without the native stage's physical compiler evidence.
                    if (!effective_material.at("custom").as<bool>()) {
                        const auto& shader_source = effective_material.at("shader");
                        Json program = Json::object();
                        for (const auto* field :
                             {"vertexSource", "fragmentSource", "varyingDefinition"})
                            program[field] = shader_source.at(field);
                        program["interfaceContract"] = effective_material.at("interfaceContract");
                        program["interfaceFingerprint"] =
                            effective_material.at("interfaceFingerprint");
                        if (effective_material.contains("parameterLut"))
                            program["parameterLut"] = true;
                        const auto key =
                            "preset-" + effective_material.at("preset").as<std::string>();
                        material_programs[id][key] = std::move(program);
                    }
                }
            }
            state.material_records = materials;
            state.material_assets = assets;
            state.material_sources = current_material_sources;
            state.material_programs = std::move(material_programs);
            state.material_effective = std::move(material_effective);
            result["materialCompilerPrograms"] = state.material_programs;
            result["materialEffectiveInputs"] = state.material_effective;
        }
        const auto previous_external_sources = std::move(state.external_projection_sources);
        state.external_projection_sources = current_projection_sources;
        capture_external_projection_records(state, source, &previous_external_sources);
    }
    if (external_stages) {
        {
            ScopedPhysicalValidationStage physical(work_counts, physical_stages, "fontCoverage");
            validate_or_reuse_font_result(state, source, result);
        }
        check();
        if (!state.material_programs.empty()) {
            const auto* source_revisions = source.revisions();
            if (!source_revisions)
                return false;
            ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                                   "shaderValidation");
            validate_material_stage(state, root, state.material_programs, state.material_effective,
                                    *source_revisions, result, source.working_shaders,
                                    options.checkpoint);
        } else {
            for (const auto* counter :
                 {"shaderStageReuses", "shaderValidationCalls", "shaderCompileRuns",
                  "shaderProgramsReused", "shaderOutputProofs", "materialInterfaceValidations",
                  "materialInterfaceReuses"})
                result["work"][counter] = 0;
        }
    }
    check(); // All independent external-stage evidence has been assembled.
    const auto& revisions = source.exact_revisions;
    state.semantic_compilation_current = false;
    bool promote_semantic_candidate = false;
    if (options.full_validation && !options.compiled_eligible) {
        state.spatial_diagnostics.reset();
        state.spatial_sources.clear();
        state.spatial_label_independent_records.clear();
        state.spatial_layout_text_proofs.clear();
    }
    if (options.full_validation && options.compiled_eligible) {
        auto sources = compiled_semantic_source_revisions(&revisions);
        const auto& label_independent = source.label_independent_record;
        const bool mask_projection_matches =
            state.spatial_mask_inputs && state.spatial_mask_sources == state.spatial_sources;
        bool reuse = mask_projection_matches && state.spatial_diagnostics.has_value() &&
                     state.spatial_sources == sources;
        if (!reuse && mask_projection_matches && state.spatial_diagnostics &&
            state.spatial_diagnostics->empty() && state.spatial_sources.size() == sources.size()) {
            reuse = true;
            for (const auto& [path, revision] : sources) {
                const auto old = state.spatial_sources.find(path);
                if (old != state.spatial_sources.end() && old->second == revision)
                    continue;
                if (old != state.spatial_sources.end() &&
                    semantic_work.localization_rebuilds == 0 &&
                    semantic_work.global_stage_executions == 0) {
                    const auto prior = state.spatial_layout_text_proofs.find(path);
                    if (prior != state.spatial_layout_text_proofs.end()) {
                        const auto current = source.layout_comment_proof(path, revision);
                        if (current && *current == prior->second)
                            continue;
                    }
                }
                const auto proof = state.spatial_label_independent_records.find(path);
                const auto current = label_independent(path, revision);
                if (old == state.spatial_sources.end() ||
                    proof == state.spatial_label_independent_records.end() || !current ||
                    *current != proof->second) {
                    reuse = false;
                    break;
                }
            }
        }
        // A new shader certification may change a custom Material's model
        // channel compatibility even when its authored record is unchanged.
        if (result.contains("materialCompilerResult") &&
            json_access::value_or(result.at("work"), "shaderStageReuses", 0) == 0 &&
            std::ranges::any_of(state.material_effective.object_range(), [](const auto& member) {
                const auto& material = member.value();
                return json_access::value_or(material, "role", std::string("")) == "engine-3d" &&
                       json_access::value_or(material, "custom", false);
            }))
            reuse = false;
        const auto* semantic_identity = options.working_semantic_identity;
        SourceRevisions shader_sources;
        if (semantic_identity)
            for (const auto& [path, revision] : revisions)
                if (path.starts_with("shaders/"))
                    shader_sources.emplace(path, revision);
        const auto physical_revision = [&](const std::string& path) {
            const auto found = revisions.find(path);
            return found == revisions.end() ? std::string("absent") : found->second;
        };
        // Only the reflection consumed by semantic lowering is relevant;
        // output locations, cache bookkeeping and timings are not inputs.
        Json shader_evidence = Json::null();
        if (result.contains("materialCompilerResult")) {
            const auto& compiled = result.at("materialCompilerResult");
            if (json_access::value_or(compiled, "ok", false) &&
                json_access::value_or(compiled, "success", false)) {
                shader_evidence = Json::object();
                for (const auto& output : compiled.at("outputs").array_range()) {
                    auto& names = shader_evidence[output.at("program").as<std::string>()];
                    if (names.is_null())
                        names = Json::object();
                    for (const auto& input : output.at("reflectedInputs").array_range())
                        if (input.at("kind") == "sampled-image")
                            names[input.at("name").as<std::string>()] = true;
                }
            }
        }
        const auto compatible = [&](const auto& compilation) {
            return semantic_identity && compilation &&
                   compilation->identity == *semantic_identity &&
                   compilation->shader_sources == shader_sources &&
                   std::ranges::all_of(compilation->physical_sources,
                                       [&](const auto& entry) {
                                           return physical_revision(entry.first) == entry.second;
                                       }) &&
                   compilation->material_inputs == state.material_effective &&
                   compilation->shader_evidence == shader_evidence;
        };
        const bool semantic_reuse = compatible(state.semantic_compilation);
        const bool candidate_reuse = !semantic_reuse && compatible(state.semantic_candidate);
        // A persisted or label-independent diagnostic proof cannot certify
        // the exact compiled wire. Only the resident compiler result can.
        const bool failed_reuse =
            semantic_identity && state.failed_semantic_diagnostics &&
            state.failed_semantic_identity == *semantic_identity &&
            state.failed_semantic_sources == revisions &&
            state.failed_semantic_material_inputs == state.material_effective &&
            state.failed_semantic_shader_evidence == shader_evidence;
        if (semantic_identity)
            reuse = mask_projection_matches && (semantic_reuse || candidate_reuse || failed_reuse);
        // A restored successful wire may require a fresh mask projection
        // when the immediately preceding candidate had different inputs.
        if (semantic_identity && (semantic_reuse || candidate_reuse || failed_reuse) &&
            (!mask_projection_matches || state.spatial_mask_sources != sources)) {
            state.complete_project = source.prepare_complete_project(result);
            state.complete_project_sources = complete_project_source_revisions(&revisions);
            state.complete_project_compiler_sources = sources;
            state.spatial_mask_inputs = drop_mask_inputs(*state.complete_project);
            reuse = true;
        }
        if (semantic_reuse) {
            state.spatial_diagnostics = state.semantic_compilation->diagnostics;
            state.semantic_compilation_current = true;
        } else if (candidate_reuse) {
            state.spatial_diagnostics = state.semantic_candidate->diagnostics;
            promote_semantic_candidate = true;
        } else if (failed_reuse)
            state.spatial_diagnostics = state.failed_semantic_diagnostics;
        if (!reuse) {
            ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                                   "semanticCompilation");
            if (semantic_identity || !state.complete_project ||
                state.complete_project_compiler_sources != sources) {
                state.complete_project = source.prepare_complete_project(result);
                state.complete_project_sources = complete_project_source_revisions(&revisions);
                state.complete_project_compiler_sources = sources;
            }
            Json diagnostics = Json::array();
            const auto add = [&](std::string code, std::string path, std::string message) {
                diagnostics.push_back(Json::object({{"code", std::move(code)},
                                                    {"severity", "error"},
                                                    {"path", std::move(path)},
                                                    {"message", std::move(message)}}));
            };
            std::optional<Json> compiled;
            cli::NativeMessageWorkflowEvidence message_workflow;
            SourceRevisions physical_sources;
            const auto remember_source = [&](const std::string& path) {
                if (semantic_identity)
                    physical_sources.insert_or_assign(path, physical_revision(path));
            };
            try {
                const Json pinned_revisions = revisions;
                core::Diagnostics warnings;
                auto lower_model = noveltea::cli::pinned_model_attachment_lowerer(
                    *state.complete_project, root, pinned_revisions);
                compiled = noveltea::cli::compile_native_compiled_project(
                    *state.complete_project, nullptr,
                    [&](const std::string& path) {
                        check();
                        remember_source(path);
                        const auto revision = revisions.find(path);
                        if (revision == revisions.end() || revision->second == "absent" ||
                            (source.working_deletions && source.working_deletions->contains(path)))
                            throw std::runtime_error("Unpinned Controller source: " + path);
                        if (source.working_overlays)
                            if (const auto overlay = source.working_overlays->find(path);
                                overlay != source.working_overlays->end()) {
                                if (!authoring::source_revision_matches(overlay->second,
                                                                        revision->second))
                                    throw std::runtime_error(
                                        "Controller source revision changed: " + path);
                                return overlay->second;
                            }
                        return noveltea::cli::read_pinned_controller_source(root, path,
                                                                            revision->second);
                    },
                    [&](const Json& authored, const std::string& path) {
                        check();
                        auto lowered = lower_model(authored, path);
                        if (semantic_identity) {
                            const auto id =
                                authored.at("asset").at("$ref").at("id").as<std::string>();
                            const auto& data =
                                state.complete_project->at("assets").at(id).at("data");
                            remember_source(data.at("source").at("path").as<std::string>());
                            for (const auto& dependency :
                                 (data.contains("modelDependencies")
                                      ? data.at("modelDependencies").as<std::vector<std::string>>()
                                      : std::vector<std::string>{}))
                                remember_source(dependency);
                        }
                        return lowered;
                    },
                    &state.material_effective, &warnings,
                    result.contains("materialCompilerResult") ? &result.at("materialCompilerResult")
                                                              : nullptr,
                    options.checkpoint, semantic_identity ? &message_workflow : nullptr);
                if (semantic_identity)
                    for (const auto& path :
                         noveltea::cli::compiled_project_drop_mask_sources(*compiled))
                        remember_source(path);
                for (const auto& warning : warnings)
                    diagnostics.push_back(Json::object({{"code", warning.code},
                                                        {"severity", "warning"},
                                                        {"path", warning.json_pointer},
                                                        {"message", warning.message}}));
            } catch (const authoring::WorkingValidationSuperseded&) {
                throw;
            } catch (const noveltea::cli::NativeCompileDiagnostic& error) {
                compiled.reset();
                const bool markup = error.code.starts_with("rich_text.");
                add(markup || error.code.starts_with("model.") ? error.code
                                                               : "compiler.spatial.invalid",
                    error.path,
                    std::string(error.what()) +
                        (markup ? ". See .noveltea/agent/technical/ACTIVE_TEXT.md "
                                  "(noveltea agent sync)."
                                : ""));
            } catch (const std::exception& error) {
                compiled.reset();
                add("compiler.spatial.invalid", "/compiler", error.what());
            }
            if (semantic_identity && compiled) {
                state.semantic_candidate =
                    NativeDownstreamValidationCache::RetainedSemanticCompilation{
                        *semantic_identity,
                        std::move(physical_sources),
                        std::move(shader_sources),
                        state.material_effective,
                        shader_evidence,
                        std::move(*compiled),
                        std::move(message_workflow),
                        diagnostics};
                promote_semantic_candidate = true;
            } else if (semantic_identity) {
                state.failed_semantic_identity = *semantic_identity;
                state.failed_semantic_sources = revisions;
                state.failed_semantic_material_inputs = state.material_effective;
                state.failed_semantic_shader_evidence = shader_evidence;
                state.failed_semantic_diagnostics = diagnostics;
            }
            state.spatial_diagnostics = std::move(diagnostics);
            state.spatial_mask_inputs = drop_mask_inputs(*state.complete_project);
            state.spatial_label_independent_records.clear();
            state.spatial_layout_text_proofs.clear();
            for (const auto& [path, revision] : sources)
                if (auto record = label_independent(path, revision))
                    state.spatial_label_independent_records.emplace(path, std::move(*record));
                else if (auto proof = source.layout_comment_proof(path, revision))
                    state.spatial_layout_text_proofs.emplace(path, std::move(*proof));
        }
        state.spatial_sources = std::move(sources);
        state.spatial_mask_sources = state.spatial_sources;
        result["spatialDiagnostics"] = *state.spatial_diagnostics;
        result["work"]["spatialCompilerReuses"] = reuse ? 1 : 0;
        if (semantic_identity) {
            result["work"]["semanticCompilations"] = reuse ? 0 : 1;
            result["work"]["semanticCompilationReuses"] = reuse ? 1 : 0;
        }
    }
    check();
    if (external_stages || state.complete_project) {
        ScopedPhysicalValidationStage physical(work_counts, physical_stages, "maskAndModel");
        const auto mask_sources = compiled_semantic_source_revisions(&revisions);
        if (!state.spatial_mask_inputs || state.spatial_mask_sources != mask_sources) {
            if (!state.complete_project ||
                state.complete_project_compiler_sources != mask_sources) {
                state.complete_project = source.prepare_complete_project(result);
                state.complete_project_sources = complete_project_source_revisions(&revisions);
                state.complete_project_compiler_sources = mask_sources;
            }
            state.spatial_mask_inputs = drop_mask_inputs(*state.complete_project);
            state.spatial_mask_sources = mask_sources;
        }
        // Spatial compilation can advance its independent projection witness
        // before this stage. A changed Model binding or Image Asset must not
        // inherit the prior model input projection from that witness.
        SourceRevisions model_sources;
        for (const auto& [path, revision] : mask_sources)
            if (path.starts_with("records/assets/"))
                model_sources.emplace(path, revision);
        if (!state.model_inputs || state.model_input_sources != model_sources) {
            // The persisted Material stage includes the entire admitted Asset map.
            // Reuse it only with its exact verified source membership, including
            // after daemon restart, rather than assembling an unrelated Project.
            if (state.material_assets &&
                state.material_sources == material_source_revisions(&revisions)) {
                state.model_inputs = Json(Json::object({{"assets", *state.material_assets}}));
            } else {
                if (!state.complete_project ||
                    state.complete_project_compiler_sources != mask_sources) {
                    state.complete_project = source.prepare_complete_project(result);
                    state.complete_project_sources = complete_project_source_revisions(&revisions);
                    state.complete_project_compiler_sources = mask_sources;
                }
                state.model_inputs = Json(Json::object(
                    {{"assets", json_access::value_or(*state.complete_project, "assets",
                                                      Json(Json::object()))}}));
            }
            state.model_input_sources = std::move(model_sources);
        }
        std::size_t inspections = 0;
        result["dropMaskDiagnostics"] = native_project_drop_mask_diagnostics(
            *state.spatial_mask_inputs, root, revisions, &state.drop_mask_inspections, &inspections,
            source.working_overlays, source.working_deletions);
        result["work"]["dropMaskInspections"] = inspections;
        result["modelDiagnostics"] = native_project_model_diagnostics(
            *state.model_inputs, root, revisions, state.model_inspections, source.working_overlays,
            source.working_deletions);
        if (!options.full_validation) {
            for (const auto& finding : result.at("dropMaskDiagnostics").array_range()) {
                result["cliDiagnostics"].push_back(finding);
                if (result.contains("diagnostics"))
                    result["diagnostics"].push_back(finding);
            }
            if (!result.at("dropMaskDiagnostics").empty()) {
                result["valid"] = false;
                result["exitCode"] = 1;
            }
            for (const auto& finding : result.at("modelDiagnostics").array_range()) {
                result["cliDiagnostics"].push_back(finding);
                if (result.contains("diagnostics"))
                    result["diagnostics"].push_back(finding);
                if (json_access::value_or(finding, "severity", std::string("error")) == "error") {
                    result["valid"] = false;
                    result["exitCode"] = 1;
                }
            }
        }
    }
    if (options.full_validation) {
        result["downstreamDiagnostics"] =
            downstream_diagnostics(result, options.compiled_eligible, source);
        if (std::ranges::any_of(result.at("downstreamDiagnostics").array_range(),
                                [](const Json& finding) {
                                    return json_access::value_or(finding, "severity",
                                                                 std::string("error")) == "error";
                                })) {
            result["valid"] = false;
            result["exitCode"] = 1;
            state.semantic_compilation_current = false;
        }
    }
    check();
    const bool source_current = source.revisions() != nullptr;
    if (promote_semantic_candidate && source_current &&
        json_access::value_or(result, "valid", false)) {
        ScopedPhysicalValidationStage physical(work_counts, physical_stages,
                                               "saveContractFinalize");
        // Validation lowers with shape-only mask evidence so independent
        // physical diagnostics remain attributable. Once those stages pass,
        // finalize the very same native wire with the CLI's pinned Save
        // Contract implementation, without assembling a runtime package.
        const Json pinned_revisions = revisions;
        auto& wire = state.semantic_candidate->wire;
        wire["saveContract"] =
            noveltea::cli::compiled_project_save_contract(wire, &pinned_revisions);
        state.semantic_compilation = std::move(state.semantic_candidate);
        state.semantic_candidate.reset();
        state.semantic_compilation_current = true;
    }
    return source_current;
}

} // namespace noveltea::tooling
