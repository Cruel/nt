#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::tooling {

struct NativeOperationResult {
    int exit_code = 1;
    std::string response_json;
};

[[nodiscard]] NativeOperationResult compile_shaders(std::string_view request_json);
[[nodiscard]] NativeOperationResult run_headless_test(std::string_view request_json);
[[nodiscard]] NativeOperationResult run_test_suite(std::string_view request_json);
[[nodiscard]] NativeOperationResult run_ui_test(std::string_view request_json);
using RetainedTestProgress = std::function<void(std::size_t, std::size_t, std::string_view)>;

// Only the retained artifact owner may supply this immutable resource tree.
// Keep the public standalone runner request contract unchanged.
[[nodiscard]] nlohmann::json run_retained_artifact_test(const std::filesystem::path& artifact_root,
                                                        const nlohmann::json& shader_variants,
                                                        const nlohmann::json& catalog,
                                                        const nlohmann::json& test_id,
                                                        const std::function<bool()>& cancelled,
                                                        const RetainedTestProgress& progress = {});
[[nodiscard]] NativeOperationResult export_package(std::string_view request_json);
[[nodiscard]] NativeOperationResult validate_font_coverage(std::string_view request_json);
// Resident-only proof from the native Project watcher. Not exposed to the JSON
// boundary or persisted: an offline edit must never borrow a prior watch epoch.
struct FontCoverageSourceProofs {
    struct Source {
        std::string observed_revision;
        std::string exact_content_revision;
    };
    std::map<std::string, Source> project_fonts;
    std::uint64_t watch_epoch = 0;
};

struct FontCoverageStyleSpec {
    double font_size = 24.0;
    double letter_spacing = 0.0;
    std::map<std::string, std::uint32_t> open_type_features;
    std::string text_style;
    std::string style_signature;
    bool explicit_typography = false;
    bool operator==(const FontCoverageStyleSpec&) const = default;
};

struct FontCoverageMessageUse {
    std::string message_id;
    std::string source_path;
    std::string text;
    static constexpr std::uint32_t kDefaultIndex = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t font_stack_index = kDefaultIndex;
    std::uint32_t style_index = kDefaultIndex;
    bool operator==(const FontCoverageMessageUse&) const = default;
};

struct FontCoverageLocaleInput {
    std::string locale;
    bool supported = false;
    bool has_active_text = false;
    std::vector<std::string> default_fonts;
    std::vector<std::vector<std::string>> font_stacks;
    std::vector<FontCoverageStyleSpec> styles;
    std::vector<FontCoverageMessageUse> messages;
    // Sorted distinct logical font paths referenced by this locale (includes kSystemFontAsset).
    std::vector<std::string> font_sources;
    // Canonical dependency fingerprint of this locale's exact coverage inputs.
    std::string locale_fingerprint;
    bool operator==(const FontCoverageLocaleInput&) const = default;
};

struct FontCoverageProjection {
    std::vector<FontCoverageLocaleInput> locales;
    // False when restored as compact key-only summaries from the persisted stage ledger.
    bool materialized = true;
    bool operator==(const FontCoverageProjection&) const = default;
};

[[nodiscard]] std::string
compute_font_coverage_locale_fingerprint(const FontCoverageLocaleInput& locale);
[[nodiscard]] nlohmann::json validate_font_coverage_structured(
    const std::filesystem::path& project_root, const FontCoverageProjection& projection,
    const std::map<std::string, std::string>* observed_project_revisions,
    FontCoverageSourceProofs& proofs,
    const std::function<const FontCoverageProjection*()>& materialize_on_miss = {});
[[nodiscard]] NativeOperationResult
validate_font_coverage(std::string_view request_json,
                       const std::map<std::string, std::string>* observed_project_revisions,
                       FontCoverageSourceProofs& proofs);
// Optional same-build ledger data; imported entries must establish fresh physical authority.
std::string font_coverage_ledger();
nlohmann::json font_coverage_ledger_json();
bool restore_font_coverage_ledger(std::string_view snapshot);
bool restore_font_coverage_ledger_json(const nlohmann::json& value);
// Fast fail-closed fence for already-certified system font bytes; Linux's
// inode+parent watches must still match current file metadata.
std::uint64_t retained_font_system_sources_generation();
// In-process typed entrypoint for the native CLI. External callers continue
// to use the bounded, single-dispatch C JSON ABI.
[[nodiscard]] nlohmann::json execute_native_project_command(const nlohmann::json& request);
// Release the short-lived CLI's native Project resident before process-local
// validation statics begin their C++ teardown.
void release_native_disk_validation_owner() noexcept;
[[nodiscard]] NativeOperationResult inspect_font(std::string_view request_json);
[[nodiscard]] NativeOperationResult invoke_legacy_command(std::string_view command,
                                                          std::string_view request_json);

} // namespace noveltea::tooling
