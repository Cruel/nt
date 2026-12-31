#include "native_working_runtime_artifacts.hpp"
#include <noveltea/core/json_access.hpp>
#include "tooling_native.hpp"

#include "native_runtime_artifact.hpp"
#include "native_runtime_asset_references.hpp"
#include "native_runtime_physical.hpp"
#include "native_runtime_paths.hpp"
#include "native_runtime_preparation_profile.hpp"
#include "pseudo_localization.hpp"
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/shader_binary_integrity.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <random>
#include <set>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::tooling {
namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;
namespace fs = std::filesystem;
using cli::runtime_path_from_utf8;
using cli::runtime_path_to_utf8;
using cli::runtime_preparation_count;
using cli::RuntimePreparationMetric;
using cli::RuntimePreparationTimer;

std::string digest(std::string_view bytes)
{
    RuntimePreparationTimer timer(RuntimePreparationMetric::runtimeArtifactShaMicros);
    runtime_preparation_count(RuntimePreparationMetric::runtimeArtifactShaBytes, bytes.size());
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

std::set<std::uint32_t> active_text_line_messages(const Json& compiled)
{
    std::set<std::uint32_t> result;
    for (const auto& dialogue : compiled.at("definitions").at("dialogues").array_range())
        for (const auto& block : dialogue.at("program").at("blocks").array_range()) {
            const auto* segments = json_access::member(block, "segments");
            if (!segments)
                continue;
            for (const auto& segment : segments->array_range()) {
                const auto* text = json_access::member(segment, "text");
                if (text && text->at("markup") == "active-text" &&
                    text->at("source").at("kind") == "message")
                    result.insert(text->at("source").at("id").as<std::uint32_t>());
            }
        }
    return result;
}

// Moves cue placements into the pseudo-localized text of `entry`, which still holds its source.
void pseudo_localize_cues(Json& entry, core::TextMarkup markup)
{
    const auto* arguments = json_access::member(entry, "arguments");
    const bool has_arguments = arguments && !arguments->empty();
    std::vector<std::vector<std::size_t>> leaves;
    if (entry.contains("pattern")) {
        for (const auto& node : entry.at("pattern").at("nodes").array_range())
            if (node.at("kind") == "text")
                leaves.push_back(authoring::pseudo_localized_boundaries(
                    node.at("text").as<std::string>(), has_arguments, markup));
    } else {
        leaves.push_back(authoring::pseudo_localized_boundaries(entry.at("value").as<std::string>(),
                                                                has_arguments, markup));
    }
    // Every leaf shares one coordinate, so use the smallest transformed boundary.
    const auto moved = [&](std::size_t boundary) {
        auto result = std::numeric_limits<std::size_t>::max();
        for (const auto& leaf : leaves)
            result = std::min(result, leaf.at(std::min(boundary, leaf.size() - 1)));
        return result;
    };
    for (auto& cue : entry.at("dialogueCues").array_range()) {
        auto& position = cue.at("position");
        for (const auto* field : {"start", "end"})
            if (position.contains(field))
                position[field] = moved(position.at(field).as<std::size_t>());
    }
}

bool safe_runtime_path(const std::string& relative)
{
    if (relative.empty() || relative.find_first_of("\\:") != std::string::npos ||
        relative.find('\0') != std::string::npos || relative.starts_with('/') ||
        relative.ends_with('/') || relative.find("//") != std::string::npos)
        return false;
    const auto path = runtime_path_from_utf8(relative);
    return path == path.lexically_normal() && !path.has_root_path() &&
           std::ranges::none_of(path, [](const auto& part) {
               return part == "." || part == ".." || part == ".noveltea";
           });
}

void write_bytes(const fs::path& path, std::string_view bytes)
{
    RuntimePreparationTimer timer(RuntimePreparationMetric::runtimeArtifactWriteMicros);
    runtime_preparation_count(RuntimePreparationMetric::runtimeArtifactWriteBytes, bytes.size());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
    if (!file)
        throw std::runtime_error("Cannot stage native runtime bytes.");
}

std::string read_bytes(const fs::path& path)
{
    RuntimePreparationTimer timer(RuntimePreparationMetric::runtimeArtifactReadMicros);
    constexpr auto limit = 512ull * 1024 * 1024;
    if (!fs::is_regular_file(fs::symlink_status(path)) || fs::file_size(path) > limit)
        throw std::runtime_error("Native runtime resource is not a bounded regular file.");
    const auto size = fs::file_size(path);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    std::ifstream file(path, std::ios::binary);
    if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        file.peek() != std::char_traits<char>::eof() || file.bad())
        throw std::runtime_error("Native runtime resource changed during staging.");
    runtime_preparation_count(RuntimePreparationMetric::runtimeArtifactReadBytes, bytes.size());
    return bytes;
}

void remove_tree(const fs::path& path) noexcept
{
    std::error_code ignored;
    fs::remove_all(path, ignored);
}

// The mutable physical cache is only an optimization. Published artifacts
// contain independent pinned bytes, so a budget rollover cannot invalidate
// any lease or change a loaded preview. Keep complete cache entries together
// (shader/media manifests must never survive removal of their payloads).
void trim_physical_cache(const fs::path& root) noexcept
{
    RuntimePreparationTimer timer(RuntimePreparationMetric::runtimeArtifactTrimMicros);
    try {
        constexpr std::uintmax_t byte_budget = 1024ull * 1024 * 1024;
        constexpr std::size_t file_budget = 16384;
        std::uintmax_t bytes = 0;
        std::size_t files = 0;
        for (const auto& item : fs::recursive_directory_iterator(root)) {
            if (!item.is_regular_file())
                continue;
            const auto size = item.file_size();
            if (++files > file_budget || size > byte_budget - bytes) {
                fs::remove_all(root);
                fs::create_directory(root);
                return;
            }
            bytes += size;
        }
    } catch (...) {
        // Cache reclamation is opportunistic and must not mask the original
        // preparation result. A subsequent operation or owner exit reclaims it.
    }
}

struct PhysicalCacheBudget {
    fs::path root;
    ~PhysicalCacheBudget() { trim_physical_cache(root); }
};

Json cancelled_result()
{
    return Json::object({{"status", "cancelled"}, {"diagnostics", Json::array()}});
}
} // namespace

struct WorkingRuntimeArtifacts::Content {
    fs::path path;
    std::size_t size;
    ~Content() { remove_tree(path); }
};

struct WorkingRuntimeArtifacts::Entry {
    fs::path path;
    Json key;
    std::uint64_t epoch;
    std::string fingerprint;
    Json diagnostics;
    Json shader_variants;
    std::size_t diagnostic_count = 0;
    bool has_deferred_videos = false;
    std::vector<std::shared_ptr<Content>> pins;
    ~Entry() { remove_tree(path); }
};

WorkingRuntimeArtifacts::WorkingRuntimeArtifacts() = default;
WorkingRuntimeArtifacts::~WorkingRuntimeArtifacts()
{
    leases_.clear();
    entries_.clear();
    if (!root_.empty())
        remove_tree(root_);
}

void WorkingRuntimeArtifacts::ensure_root()
{
    if (!root_.empty())
        return;
        // The editor owns a connection-private parent so it can reclaim every
        // child artifact after an abnormal exit, even before the first lease
        // has been acknowledged. Standalone certification can use system temp.
#if defined(_WIN32)
    const auto* parent = _wgetenv(L"NOVELTEA_WORKING_RUNTIME_ROOT");
#else
    const auto* parent = std::getenv("NOVELTEA_WORKING_RUNTIME_ROOT");
#endif
    const auto temp =
        fs::canonical(parent && *parent ? fs::path(parent) : fs::temp_directory_path());
    std::random_device random;
    constexpr char hex[] = "0123456789abcdef";
    const auto short_token = [&]() {
        const std::uint64_t bits =
            (static_cast<std::uint64_t>(random()) << 32) ^ static_cast<std::uint64_t>(random());
        std::string out;
        out.reserve(12);
        for (int shift = 44; shift >= 0; shift -= 4)
            out.push_back(hex[(bits >> shift) & 0xfu]);
        return out;
    };
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        auto candidate = temp / ("w-" + short_token());
        if (!fs::create_directory(candidate))
            continue;
        root_ = std::move(candidate);
        try {
            fs::permissions(root_, fs::perms::owner_all, fs::perm_options::replace);
            fs::create_directory(root_ / "physical");
            fs::create_directory(root_ / "content");
            fs::create_directory(root_ / "artifacts");
        } catch (...) {
            remove_tree(root_);
            root_.clear();
            throw;
        }
        return;
    }
    throw std::runtime_error("Cannot reserve native working runtime cache.");
}

std::shared_ptr<WorkingRuntimeArtifacts::Content>
WorkingRuntimeArtifacts::pin(std::string_view bytes, const std::string& expected)
{
    if (digest(bytes) != expected)
        throw std::runtime_error("Native runtime resource changed after physical preparation.");
    return pin_verified(bytes, expected);
}

std::shared_ptr<WorkingRuntimeArtifacts::Content>
WorkingRuntimeArtifacts::retained_content(const std::string& expected) const
{
    if (const auto found = content_.find(expected); found != content_.end())
        return found->second.lock();
    return {};
}

std::shared_ptr<WorkingRuntimeArtifacts::Content>
WorkingRuntimeArtifacts::pin_verified(std::string_view bytes, const std::string& expected)
{
    if (const auto retained = retained_content(expected)) {
        runtime_preparation_count(RuntimePreparationMetric::runtimeArtifactContentHits);
        return retained;
    }
    runtime_preparation_count(RuntimePreparationMetric::runtimeArtifactContentMisses);
    const auto path = root_ / "content" / expected.substr(7);
    // Never hard-link from a mutable Project source. Only links to our
    // independently verified private content are shared between artifacts.
    auto pinned = std::make_shared<Content>();
    pinned->path = path;
    pinned->size = bytes.size();
    write_bytes(path, bytes);
    content_.insert_or_assign(expected, pinned);
    return pinned;
}

Json WorkingRuntimeArtifacts::blocked(std::string code, std::string message, std::string path)
{
    return Json::object(
        {{"status", "blocked"},
         {"diagnostics",
          Json::array({Json::object({{"code", std::move(code)},
                                     {"severity", "error"},
                                     {"path", path},
                                     {"message", std::move(message)},
                                     {"category", "Runtime package readiness"},
                                     {"boundaries", Json::array({"runtime-package"})},
                                     {"ownerPaths", Json::array({path})}})})}});
}

Json WorkingRuntimeArtifacts::acquire(const std::shared_ptr<Entry>& entry)
{
    const auto lease = root_.filename().string() + "-lease-" + std::to_string(++sequence_);
    leases_.emplace(lease, entry);
    return Json::object(
        {{"status", "prepared"},
         {"leaseId", lease},
         {"artifactId", root_.filename().string() + "-" + entry->path.filename().string()},
         {"root", runtime_path_to_utf8(entry->path)},
         {"manifestPath", runtime_path_to_utf8(entry->path / "manifest.json")},
         {"sourceFingerprint", entry->fingerprint},
         {"diagnosticCount", entry->diagnostic_count},
         {"diagnosticsPath", runtime_path_to_utf8(entry->path / "diagnostics.json")},
         {"diagnostics", entry->diagnostics}});
}

void WorkingRuntimeArtifacts::evict()
{
    constexpr std::size_t max_unleased = 3;
    std::size_t unleased = 0;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->use_count() == 1 && ++unleased > max_unleased)
            it = entries_.erase(it);
        else
            ++it;
    }
    std::erase_if(content_, [](const auto& entry) { return entry.second.expired(); });
    std::erase_if(source_pins_, [](const auto& entry) { return entry.second.content.expired(); });
}

bool WorkingRuntimeArtifacts::release(const std::string& lease)
{
    const auto removed = leases_.erase(lease) != 0;
    evict();
    return removed;
}

Json WorkingRuntimeArtifacts::run_test(const std::string& lease, const Json& catalog,
                                       const Json& test_id, const std::function<bool()>& cancelled,
                                       const RetainedTestProgress& progress) const
{
    const auto entry = leases_.find(lease);
    if (entry == leases_.end())
        throw std::runtime_error("Unknown retained Test artifact lease.");
    const auto report = run_retained_artifact_test(
        entry->second->path, entry->second->shader_variants, catalog, test_id, cancelled, progress);
    if (cancelled && cancelled())
        return cancelled_result();
    // A suite can contain many complete traces. Keep those bytes out of the
    // bounded validation acknowledgment; only a connection-private result
    // descriptor crosses the framing boundary.
    const auto path = root_ / "test-response.json";
    write_bytes(path, json_access::dump(report));
    return Json::object({{"status", "executed"}, {"responsePath", runtime_path_to_utf8(path)}});
}

void WorkingRuntimeArtifacts::discard_test_response() const noexcept
{
    if (!root_.empty())
        remove_tree(root_ / "test-response.json");
}

Json WorkingRuntimeArtifacts::prepare(const Inputs& inputs, const std::function<bool()>& cancelled,
                                      bool& reused)
{
    reused = false;
    const auto stopped = [&] { return cancelled && cancelled(); };
    if (stopped())
        return cancelled_result();
    try {
        RuntimePreparationTimer timer(RuntimePreparationMetric::runtimeArtifactKeyMicros);
        // This identity contains only fragment/source digests and the small
        // output profile, never a serialized Project or compiled payload.
        Json key = Json::object({{"dependencies", inputs.dependency_identity},
                                 {"profile", inputs.profile},
                                 {"previewLocale", inputs.preview_locale},
                                 {"exportQualityVideo", inputs.export_quality_video},
                                 {"deferUnreadyVideos", inputs.defer_unready_videos}});
        if (inputs.watch_epoch != 0) {
            for (auto it = entries_.begin(); it != entries_.end(); ++it) {
                // Each offer has a freshly admitted source-generation
                // fence. Identical effective byte proofs can survive an
                // epoch change (notably a Save of already staged content).
                // An unproved epoch is never eligible for cache reuse.
                // Entries with deferred videos skip reuse so newly cached
                // videos are picked up immediately on Play restart.
                if ((*it)->epoch == 0 || (*it)->has_deferred_videos || (*it)->key != key)
                    continue;
                auto entry = *it;
                entry->epoch = inputs.watch_epoch;
                entries_.splice(entries_.begin(), entries_, it);
                if (stopped())
                    return cancelled_result();
                reused = true;
                return acquire(entry);
            }
        }
        ensure_root();
        std::erase_if(source_pins_,
                      [](const auto& entry) { return entry.second.content.expired(); });
        const auto fingerprint = digest(json_access::dump(key));
        timer.finish();
        const auto assemble = [&](const Json& project, const Json& compiled) {
            RuntimePreparationTimer assembly(
                RuntimePreparationMetric::runtimeArtifactAssemblyMicros);
            return cli::prepare_native_runtime_artifact(
                project, compiled, cli::native_runtime_asset_references(inputs.project),
                inputs.profile, inputs.effective_materials,
                runtime_path_to_utf8(inputs.project_root), nullptr, fingerprint,
                inputs.preview_locale, &inputs.message_workflow);
        };
        Json assembled;
        if (inputs.preview_locale == authoring::pseudo_preview_locale) {
            RuntimePreparationTimer pseudo(RuntimePreparationMetric::runtimeArtifactPseudoMicros);
            // Pseudo localization is a physical output projection of the
            // retained semantic catalog, not another semantic compilation.
            auto project = inputs.project;
            auto compiled = inputs.compiled;
            auto& localization = project.at("localization");
            const auto source = localization.at("sourceLocale").as<std::string>();
            const auto locale = authoring::pseudo_runtime_locale(source);
            auto definition = localization.at("locales").at(source);
            definition["parentLocale"] = source;
            definition["supported"] = true;
            localization["locales"][locale] = std::move(definition);
            auto& runtime = compiled.at("localization");
            auto& definitions = runtime.at("locales");
            const auto found =
                std::find_if(definitions.array_range().begin(), definitions.array_range().end(),
                             [&](const Json& item) { return item.at("locale") == source; });
            if (found == definitions.array_range().end())
                throw std::runtime_error("Pseudo preview source locale was not compiled.");
            auto runtime_definition = *found;
            runtime_definition["locale"] = locale;
            runtime_definition["parentLocale"] = source;
            runtime_definition["supported"] = true;
            definitions.erase(
                std::remove_if(definitions.array_range().begin(), definitions.array_range().end(),
                               [&](const Json& item) { return item.at("locale") == locale; }),
                definitions.array_range().end());
            definitions.push_back(std::move(runtime_definition));
            auto& catalogs = runtime.at("catalogs");
            const auto catalog =
                std::find_if(catalogs.array_range().begin(), catalogs.array_range().end(),
                             [&](const Json& item) { return item.at("locale") == source; });
            if (catalog == catalogs.array_range().end())
                throw std::runtime_error("Pseudo preview source catalog was not compiled.");
            auto translated = *catalog;
            translated["locale"] = locale;
            const auto active_text = active_text_line_messages(compiled);
            for (auto& entry : translated.at("entries").array_range()) {
                if (entry.contains("dialogueCues"))
                    pseudo_localize_cues(
                        entry, active_text.contains(entry.at("messageId").as<std::uint32_t>())
                                   ? core::TextMarkup::ActiveText
                                   : core::TextMarkup::Plain);
                const auto transformed =
                    authoring::pseudo_localize_text(entry.at("value").as_string_view());
                entry["value"] = transformed.text;
                if (entry.contains("pattern"))
                    for (auto& node : entry.at("pattern").at("nodes").array_range())
                        if (node.at("kind") == "text")
                            node["text"] =
                                authoring::pseudo_localize_text(node.at("text").as_string_view())
                                    .text;
            }
            catalogs.erase(
                std::remove_if(catalogs.array_range().begin(), catalogs.array_range().end(),
                               [&](const Json& item) { return item.at("locale") == locale; }),
                catalogs.array_range().end());
            catalogs.push_back(std::move(translated));
            pseudo.finish();
            assembled = assemble(project, compiled);
        } else {
            assembled = assemble(inputs.project, inputs.compiled);
        }
        if (json_access::value_or(assembled, "status", std::string("")) != "prepared")
            return assembled;
        if (stopped())
            return cancelled_result();
        timer.next(RuntimePreparationMetric::runtimeArtifactAdmissionCopyMicros);
        const Json admitted =
            Json::object({{"project", inputs.project},
                          {"sourceRevisions", inputs.revisions},
                          {"materialEffectiveInputs", inputs.effective_materials}});
        const PhysicalCacheBudget budget{root_ / "physical"};
        fs::create_directories(budget.root);
        // Pin each proved source at the moment its admitted bytes are read.
        // Hold these pins until all manifest links are installed. Reusing a
        // cryptographic digest requires exact byte equality with the prior
        // private copy, not just matching an XXH admission identity.
        std::map<std::string, std::shared_ptr<Content>> source_pins;
        const cli::WorkingRuntimePhysicalInputs physical{
            budget.root,
            inputs.overlays,
            inputs.deletions,
            [&](const std::string& relative, const std::string& revision, std::string_view bytes) {
                if (const auto found = source_pins_.find(relative);
                    found != source_pins_.end() && found->second.revision == revision) {
                    if (const auto retained = found->second.content.lock();
                        retained && retained->size == bytes.size() &&
                        read_bytes(retained->path) == bytes) {
                        source_pins.emplace(found->second.sha256, retained);
                        return found->second.sha256;
                    }
                }
                const auto hash = digest(bytes);
                auto pinned = pin_verified(bytes, hash);
                source_pins.emplace(hash, pinned);
                source_pins_.insert_or_assign(relative, SourcePin{revision, hash, pinned});
                return hash;
            },
            &models_,
            true,
            inputs.export_quality_video,
            inputs.defer_unready_videos};
        timer.next(RuntimePreparationMetric::runtimeArtifactPhysicalMicros);
        auto prepared = cli::prepare_native_runtime_physical(
            assembled.at("artifact"), admitted, runtime_path_to_utf8(inputs.project_root), stopped,
            &physical);
        if (json_access::value_or(prepared, "status", std::string("")) != "prepared")
            return prepared;
        if (stopped())
            return cancelled_result();
        timer.next(RuntimePreparationMetric::runtimeArtifactStageMicros);
        auto entry = std::make_shared<Entry>();
        entry->path = root_ / "artifacts" / std::to_string(++sequence_);
        entry->key = std::move(key);
        entry->epoch = inputs.watch_epoch;
        entry->fingerprint = fingerprint;
        const auto& artifact = prepared.at("artifact");
        entry->has_deferred_videos = artifact.contains("deferredVideos") &&
                                     artifact.at("deferredVideos").is_array() &&
                                     !artifact.at("deferredVideos").empty();
        const auto& diagnostics = artifact.at("diagnostics");
        entry->diagnostic_count = diagnostics.size();
        // Play displays six normalized findings. Retain the complete native
        // batch for tooling consumers without retransmitting thousands of
        // localization warnings with each independent lease.
        entry->diagnostics = Json::array();
        for (const auto& diagnostic : diagnostics.array_range())
            if (entry->diagnostics.size() < 6 ||
                json_access::value_or(diagnostic, "severity", std::string("")) == "error")
                entry->diagnostics.push_back(diagnostic);
        if (!fs::create_directory(entry->path))
            throw std::runtime_error("Cannot reserve immutable runtime artifact.");
        write_bytes(entry->path / "diagnostics.json", json_access::dump(diagnostics));
        fs::create_directory(entry->path / "resources");
        Json files = Json::array();
        std::set<std::string> paths;
        const auto add = [&](const std::string& relative, const std::shared_ptr<Content>& content,
                             const std::string& expected) {
            if (!safe_runtime_path(relative) || !paths.insert(relative).second)
                throw std::runtime_error("Invalid or duplicate native runtime resource path.");
            RuntimePreparationTimer link(RuntimePreparationMetric::runtimeArtifactLinkMicros);
            const auto path = entry->path / "resources" / runtime_path_from_utf8(relative);
            fs::create_directories(path.parent_path());
            std::error_code error;
            fs::create_hard_link(content->path, path, error);
            if (error)
                fs::copy_file(content->path, path);
            entry->pins.push_back(content);
            files.push_back(Json::object(
                {{"runtimePath", relative}, {"sha256", expected}, {"byteSize", content->size}}));
        };
        const auto& options = artifact.at("packageOptions");
        entry->shader_variants = options.at("shaderVariants");
        for (const auto& file : options.at("fileEntries").array_range()) {
            if (stopped())
                return cancelled_result();
            const auto expected = file.at("expectedSha256").as<std::string>();
            // Every ordinary file has been pinned from admitted bytes above;
            // derived model/media files have an actual SHA-256 proof from
            // physical preparation. A retained immutable copy with that
            // digest is already the exact payload this artifact needs.
            auto content = retained_content(expected);
            if (content)
                runtime_preparation_count(RuntimePreparationMetric::runtimeArtifactContentHits);
            else
                content =
                    pin(read_bytes(runtime_path_from_utf8(file.at("source").as<std::string>())),
                        expected);
            add(file.at("packagePath").as<std::string>(), content, expected);
        }
        for (const auto& text : options.at("textEntries").array_range()) {
            if (stopped())
                return cancelled_result();
            const auto bytes = text.at("text").as_string_view();
            const auto hash = digest(bytes);
            add(text.at("packagePath").as<std::string>(), pin_verified(bytes, hash), hash);
        }
        const auto required = artifact.at("requiredShaderBinaryPaths").as<std::set<std::string>>();
        const auto shader_metadata =
            (artifact.contains("shaderMaterialMetadata") ? artifact.at("shaderMaterialMetadata")
                                                         : Json::null());
        const auto shader_revisions = core::shader_binary_revisions(shader_metadata, required);
        if (!shader_revisions)
            throw std::runtime_error("Native runtime shader proof is incomplete.");
        for (const auto& [relative, proof] : *shader_revisions) {
            if (stopped())
                return cancelled_result();
            auto content = json_access::value_or(inputs.profile, "compileShadersBeforeExport", true)
                               ? retained_content(proof.sha256)
                               : nullptr;
            if (content)
                runtime_preparation_count(RuntimePreparationMetric::runtimeArtifactContentHits);
            else
                content = pin(read_bytes(runtime_path_from_utf8(
                                             options.at("shaderAssetRoot").as<std::string>()) /
                                         runtime_path_from_utf8(relative)),
                              proof.sha256);
            if (content->size != proof.byte_size)
                throw std::runtime_error("Native runtime shader size changed after preparation.");
            add(relative, content, proof.sha256);
        }
        timer.next(RuntimePreparationMetric::runtimeArtifactManifestMicros);
        const auto gameplay = artifact.at("gameplayJson").as_string_view();
        write_bytes(entry->path / "gameplay.json", gameplay);
        Json manifest = Json::object({{"gameplayPath", "gameplay.json"},
                                      {"gameplaySha256", digest(gameplay)},
                                      {"gameplayByteSize", gameplay.size()},
                                      {"shaderMetadataPath", nullptr},
                                      {"files", std::move(files)}});
        if (!shader_metadata.is_null()) {
            const auto bytes = json_access::dump(shader_metadata);
            write_bytes(entry->path / "shader-materials.json", bytes);
            manifest["shaderMetadataPath"] = "shader-materials.json";
            manifest["shaderMetadataSha256"] = digest(bytes);
            manifest["shaderMetadataByteSize"] = bytes.size();
        }
        write_bytes(entry->path / "manifest.json", json_access::dump(manifest));
        if (stopped())
            return cancelled_result();
        entries_.push_front(entry);
        auto result = acquire(entry);
        evict();
        timer.finish();
        return result;
    } catch (const std::exception& error) {
        if (stopped())
            return cancelled_result();
        return blocked("native.runtime.prepare", error.what());
    }
}

} // namespace noveltea::tooling
