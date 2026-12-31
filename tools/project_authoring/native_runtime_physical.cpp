#include "native_runtime_physical.hpp"
#include "../../engine/src/core/material_parameter_lut_json.hpp"
#include <noveltea/core/json_access.hpp>
#include "native_runtime_paths.hpp"
#include "native_runtime_preparation_profile.hpp"
#include "native_runtime_media.hpp"
#include "native_compiled_project.hpp"
#include <noveltea/core/domain_ids.hpp>
#include <noveltea/core/prepared_model_paths.hpp>
#include <noveltea/core/prepared_model_codec.hpp>
#include "embedded_material_registry.hpp"

#include "source_authority.hpp"
#include "speech_semantics.hpp"
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/render/shader_compiler.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = core::json_access;
namespace fs = std::filesystem;

struct PreparationError : std::runtime_error {
    std::string code;
    std::string path;
    PreparationError(std::string reason, std::string location, std::string message)
        : std::runtime_error(std::move(message)), code(std::move(reason)), path(std::move(location))
    {
    }
};

[[nodiscard]] Json diagnostic(std::string code, std::string severity, std::string path,
                              std::string message, std::string category)
{
    return Json::object({{"code", std::move(code)},
                         {"severity", std::move(severity)},
                         {"path", path},
                         {"message", std::move(message)},
                         {"category", std::move(category)},
                         {"boundaries", Json::array({"runtime-package", "platform-export"})},
                         {"ownerPaths", Json::array({path})}});
}

[[nodiscard]] bool safe_relative(std::string_view value)
{
    if (value.empty() || value.front() == '/' || value.find('\\') != value.npos ||
        value.find(':') != value.npos)
        return false;
    const auto path = runtime_path_from_utf8(value);
    if (path.is_absolute() || path.has_root_path())
        return false;
    for (const auto& part : path)
        if (part == ".." || part == "." || part.empty())
            return false;
    return true;
}

[[nodiscard]] fs::path checked_source(const fs::path& root, const std::string& relative)
{
    if (!safe_relative(relative))
        throw PreparationError("runtime-artifact.physical-source.unsafe", "/artifact/fileEntries",
                               "Unsafe Project source path: '" + relative + "'.");
    auto cursor = root;
    for (const auto& part : runtime_path_from_utf8(relative)) {
        cursor /= part;
        std::error_code ec;
        if (fs::is_symlink(fs::symlink_status(cursor, ec)))
            throw PreparationError("runtime-artifact.physical-source.unsafe",
                                   "/artifact/fileEntries",
                                   "Project source contains a symlink: '" + relative + "'.");
    }
    if (!fs::is_regular_file(cursor))
        throw PreparationError("runtime-artifact.physical-source.missing", "/artifact/fileEntries",
                               "Missing Project source: '" + relative + "'.");
    return cursor;
}

[[nodiscard]] std::string read_bytes(const fs::path& path, std::uintmax_t max_bytes)
{
    RuntimePreparationTimer timer(RuntimePreparationMetric::runtimePhysicalReadMicros);
    const auto size = fs::file_size(path);
    if (size > max_bytes)
        throw PreparationError("runtime-artifact.physical-source.limit", "/artifact/fileEntries",
                               "Project source exceeds the preparation size limit: '" +
                                   runtime_path_to_utf8(path) + "'.");
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        throw PreparationError("runtime-artifact.physical-source.missing", "/artifact/fileEntries",
                               "Cannot read Project source: '" + runtime_path_to_utf8(path) + "'.");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        stream.peek() != std::char_traits<char>::eof() || stream.bad())
        throw PreparationError("runtime-artifact.physical-source.missing", "/artifact/fileEntries",
                               "Cannot finish Project source: '" + runtime_path_to_utf8(path) +
                                   "'.");
    runtime_preparation_count(RuntimePreparationMetric::runtimePhysicalReadCalls);
    runtime_preparation_count(RuntimePreparationMetric::runtimePhysicalReadBytes, bytes.size());
    return bytes;
}

[[nodiscard]] std::string sha256(std::string_view bytes)
{
    RuntimePreparationTimer timer(RuntimePreparationMetric::runtimePhysicalShaMicros);
    runtime_preparation_count(RuntimePreparationMetric::runtimePhysicalShaCalls);
    runtime_preparation_count(RuntimePreparationMetric::runtimePhysicalShaBytes, bytes.size());
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

// Cache files are immutable, content-addressed and installed atomically.
// The package receives the stable logical path, not the private cache path.
fs::path stage_content_file(const fs::path& root, const std::string& directory,
                            std::string_view bytes, const std::string& hash)
{
    const auto parent = root / ".noveltea/build" / directory;
    for (const auto& path : {root / ".noveltea", root / ".noveltea/build", parent})
        if (fs::is_symlink(fs::symlink_status(path)))
            throw PreparationError("model.staging_unsafe", "/artifact/fileEntries",
                                   "Prepared Model cache traverses a symlink.");
    fs::create_directories(parent);
    const auto destination = parent / hash.substr(7);
    const auto verify = [&]() {
        return !fs::is_symlink(fs::symlink_status(destination)) &&
               fs::is_regular_file(destination) &&
               sha256(read_bytes(destination, core::prepared_model_max_artifact_bytes)) == hash;
    };
    if (fs::exists(fs::symlink_status(destination))) {
        if (!verify())
            throw PreparationError("model.staging_stale", "/artifact/fileEntries",
                                   "Existing prepared Model cache file has invalid content.");
        return destination;
    }
    fs::path temporary;
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        auto candidate =
            parent / (".partial-" + std::to_string(nonce) + "-" + std::to_string(attempt));
        if (fs::create_directory(candidate)) {
            temporary = std::move(candidate);
            break;
        }
    }
    if (temporary.empty())
        throw PreparationError("model.staging_failed", "/artifact/fileEntries",
                               "Cannot reserve prepared Model staging directory.");
    struct Cleanup {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } cleanup{temporary};
    const auto file = temporary / "payload";
    {
        std::ofstream stream(file, std::ios::binary);
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        stream.close();
        if (!stream)
            throw PreparationError("model.staging_failed", "/artifact/fileEntries",
                                   "Cannot write prepared Model bytes.");
    }
    // A concurrent producer may install the same content first. Never
    // overwrite an existing cache entry with different bytes.
    std::error_code ec;
    fs::create_hard_link(file, destination, ec);
    if (!verify())
        throw PreparationError("model.staging_failed", "/artifact/fileEntries",
                               "Cannot publish verified prepared Model bytes: " + ec.message());
    return destination;
}

[[nodiscard]] std::string check_revision(const fs::path& root, const Json& revisions,
                                         const std::string& relative, std::uintmax_t max_bytes,
                                         const WorkingRuntimePhysicalInputs* working,
                                         std::size_t* pinned_size);

// All consumed Model bytes, including external buffers and images, are part
// of the physical key. Reprove them even on a hit: a stale admission must not
// be disguised by a previously prepared output.
std::map<std::string, std::string> prove_model_sources(const Json& data, const fs::path& root,
                                                       const Json& revisions,
                                                       const WorkingRuntimePhysicalInputs& working)
{
    std::set<std::string> paths{data.at("source").at("path").as<std::string>()};
    for (const auto& path : data.get_value_or<std::vector<std::string>>("modelDependencies",
                                                                        std::vector<std::string>{}))
        paths.insert(path);
    std::map<std::string, std::string> hashes;
    for (const auto& path : paths) {
        if (working.overlays.contains(path) || working.deletions.contains(path))
            throw PreparationError("model.source_revision", "/sourceRevisions",
                                   "Model source is not available in the working generation: " +
                                       path);
        hashes.emplace(path, check_revision(root, revisions, path, core::model_limits::source_bytes,
                                            &working, nullptr));
    }
    return hashes;
}

void prepare_runtime_models(Json& artifact, const Json& project, const Json& revisions,
                            const fs::path& root, const std::function<bool()>& cancelled,
                            const fs::path& output_root = {},
                            const WorkingRuntimePhysicalInputs* working = nullptr)
{
    auto& entries = artifact.at("fileEntries");
    auto& package = artifact.at("packageOptions").at("fileEntries");
    Json images = Json::array();
    std::set<std::string> paths;
    for (const auto& entry : entries.array_range())
        paths.insert(entry.at("packagePath").as<std::string>());
    for (auto& entry : entries.array_range()) {
        if (cancelled && cancelled())
            return;
        if (entry.at("kind") != "model")
            continue;
        const auto id = entry.at("assetId").as<std::string>();
        const auto owner = "/assets/" + id + "/data";
        const auto& data = project.at("assets").at(id).at("data");
        const auto source_path = data.at("source").at("path").as<std::string>();
        const auto hashes = working ? prove_model_sources(data, root, revisions, *working)
                                    : std::map<std::string, std::string>{};
        auto* cache = working ? working->models : nullptr;
        Json physical_files = Json::null();
        Json attribution = Json::null();
        if (cache) {
            const auto found = cache->entries.find(id);
            if (found != cache->entries.end() && found->second.source_path == source_path &&
                found->second.source_hashes == hashes &&
                std::ranges::all_of(found->second.files.array_range(), [&](const Json& file) {
                    const auto path = runtime_path_from_utf8(file.at("source").as<std::string>());
                    return path.parent_path() == output_root / ".noveltea/build/prepared-models" &&
                           fs::is_regular_file(fs::symlink_status(path));
                })) {
                // Final package proof below verifies the generated files'
                // cryptographic hashes before any bytes can be leased.
                physical_files = found->second.files;
                attribution = found->second.attribution;
                runtime_preparation_count(RuntimePreparationMetric::runtimeModelCacheHits);
            }
        }
        const auto package_path = entry.at("packagePath").as<std::string>();
        if (physical_files.is_null()) {
            runtime_preparation_count(RuntimePreparationMetric::runtimeModelImports);
            const auto prepared = prepare_pinned_model_asset(data, root, revisions, owner);
            if (working) {
                // Compare the importer-consumed source proofs with the exact
                // input key, not just the later filesystem state.
                std::map<std::string, std::string> consumed{{source_path, prepared.source_hash}};
                const fs::path source(std::u8string(source_path.begin(), source_path.end()));
                for (const auto& dependency : prepared.dependencies) {
                    const auto relative = (source.parent_path() /
                                           fs::path(std::u8string(dependency.relative_path.begin(),
                                                                  dependency.relative_path.end())))
                                              .generic_u8string();
                    consumed.emplace(std::string(relative.begin(), relative.end()),
                                     dependency.content_hash);
                }
                if (consumed != hashes)
                    throw PreparationError("model.source_revision", owner,
                                           "Model bytes changed during preparation.");
            }
            if (prepared.model.vrm) {
                const auto& meta = prepared.model.vrm->meta;
                std::string authors;
                for (const auto& author : meta.authors) {
                    if (!authors.empty())
                        authors += ", ";
                    authors += author;
                }
                attribution = Json::object(
                    {{"code", "model.vrm_attribution"},
                     {"severity", "info"},
                     {"category", "Assets"},
                     {"path", owner},
                     {"message", meta.name + " — " + authors + " (" + meta.license_url + ")"},
                     {"boundaries", Json::array({"authoring", "runtime-package"})},
                     {"ownerPaths", Json::array({owner})}});
            }
            auto files = authoring::prepare_model_files(id, prepared);
            if (!files)
                throw PreparationError(files.error().code, owner, files.error().message);
            physical_files = Json::array();
            for (const auto& file : files.value()) {
                if (cancelled && cancelled())
                    return;
                const std::string_view bytes(reinterpret_cast<const char*>(file.bytes.data()),
                                             file.bytes.size());
                const auto hash = sha256(bytes);
                const auto source = runtime_path_to_utf8(stage_content_file(
                    output_root.empty() ? root : output_root, "prepared-models", bytes, hash));
                physical_files.push_back(Json::object({{"source", source},
                                                       {"packagePath", file.path},
                                                       {"storage", "stored"},
                                                       {"expectedSha256", hash}}));
            }
            if (cache) {
                // Keep the metadata bounded independently of the physical
                // cache's byte/file budget. A missing payload is a miss.
                constexpr std::size_t max_model_entries = 256;
                if (!cache->entries.contains(id) && cache->entries.size() >= max_model_entries)
                    cache->entries.erase(cache->entries.begin());
                cache->entries.insert_or_assign(
                    id, WorkingRuntimeModelCache::Entry{source_path, hashes, physical_files,
                                                        attribution});
            }
        }
        if (!attribution.is_null()) {
            if (!artifact.contains("diagnostics"))
                artifact["diagnostics"] = Json::array();
            artifact["diagnostics"].push_back(std::move(attribution));
        }
        if (physical_files.empty() ||
            package_path != physical_files.at(0).at("packagePath").as<std::string>())
            throw PreparationError("model.staging_path", owner,
                                   "Compiled Model path does not match prepared artifact path.");
        for (auto physical : physical_files.array_range()) {
            if (cancelled && cancelled())
                return;
            const auto& file_path = physical.at("packagePath").as<std::string>();
            if (file_path == package_path) {
                const auto previous = std::find_if(
                    package.array_range().begin(), package.array_range().end(),
                    [&](const Json& item) {
                        return item.at("packagePath").as<std::string>() == package_path;
                    });
                if (previous == package.array_range().end())
                    throw PreparationError("model.staging_path", owner,
                                           "Model package entry is missing.");
                *previous = physical;
                entry["source"] = physical.at("source");
                entry["storage"] = "stored";
                entry["expectedSha256"] = physical.at("expectedSha256");
            } else {
                if (!paths.insert(file_path).second)
                    throw PreparationError("model.staging_path", owner,
                                           "Prepared Model image path conflicts.");
                package.push_back(physical);
                physical["assetId"] = id;
                physical["kind"] = "prepared-model-image";
                images.push_back(std::move(physical));
            }
        }
    }
    const auto count = images.size();
    for (auto& image : images.array_range())
        entries.push_back(std::move(image));
    artifact["manifestPreview"]["entryCount"] =
        artifact["manifestPreview"]["entryCount"].as<std::size_t>() + count;
    artifact["manifestPreview"]["assetCount"] = entries.size();
}

[[nodiscard]] std::string check_revision(const fs::path& root, const Json& revisions,
                                         const std::string& relative,
                                         std::uintmax_t max_bytes = 256ull * 1024 * 1024,
                                         const WorkingRuntimePhysicalInputs* working = nullptr,
                                         std::size_t* pinned_size = nullptr)
{
    if (!revisions.contains(relative) || !revisions.at(relative).is_string())
        throw PreparationError("runtime-artifact.physical-source.unpinned", "/sourceRevisions",
                               "Project source was not admitted: '" + relative + "'.");
    if (!safe_relative(relative))
        throw PreparationError("runtime-artifact.physical-source.unsafe", "/sourceRevisions",
                               "Unsafe Project source path: '" + relative + "'.");
    const auto overlay = working ? working->overlays.find(relative)
                                 : std::map<std::string, std::string>::const_iterator{};
    const bool has_overlay = working && overlay != working->overlays.end();
    if (has_overlay && !relative.starts_with("scripts/") && !relative.starts_with("shaders/") &&
        !relative.starts_with("records/layouts/"))
        throw PreparationError("runtime-artifact.physical-source.unsafe", "/sourceRevisions",
                               "Only loose text sources may be overlaid.");
    if (working && !has_overlay && working->deletions.contains(relative))
        throw PreparationError("runtime-artifact.physical-source.missing", "/sourceRevisions",
                               "Deleted working source: '" + relative + "'.");
    const auto bytes =
        has_overlay ? overlay->second : read_bytes(checked_source(root, relative), max_bytes);
    if (bytes.size() > max_bytes)
        throw PreparationError("runtime-artifact.physical-source.limit", "/sourceRevisions",
                               "Working source exceeds the preparation size limit.");
    // Local admission identities use XXH3-128. The package manifest still
    // requires an independent cryptographic SHA-256.
    if (!authoring::source_revision_matches(bytes, revisions.at(relative).as<std::string>()))
        throw PreparationError("runtime-artifact.physical-source.stale", "/sourceRevisions",
                               "Project source changed after admission: '" + relative + "'.");
    if (pinned_size && working && working->pin_source) {
        *pinned_size = bytes.size();
        return working->pin_source(relative, revisions.at(relative).as<std::string>(), bytes);
    }
    return sha256(bytes);
}

// Compiles the current tracks of each packaged recording. The authored JSON never enters a package.
void prepare_runtime_speech(Json& artifact, const Json& project, const Json& revisions,
                            const fs::path& root, const std::function<bool()>& cancelled,
                            const fs::path& output_root,
                            const WorkingRuntimePhysicalInputs* working)
{
    std::vector<std::string> recordings;
    for (const auto& entry : artifact.at("fileEntries").array_range())
        if ((entry.at("kind") == "audio" || entry.at("kind") == "prepared-audio") &&
            project.at("assets")
                .at(entry.at("assetId").as<std::string>())
                .at("data")
                .contains("speechSidecar"))
            recordings.push_back(entry.at("assetId").as<std::string>());
    if (recordings.empty())
        return;
    authoring::SpeechProject speech_project(
        json_access::dump(project.at("localization")),
        [&](std::string_view family, std::string_view id) -> std::optional<std::string> {
            const auto* records = json_access::member(project, family);
            const auto* record = records ? json_access::member(*records, id) : nullptr;
            return record ? std::optional(json_access::dump(*record)) : std::nullopt;
        });
    // Adding a member can move the others, so do it before taking references.
    if (!artifact.contains("diagnostics"))
        artifact["diagnostics"] = Json::array();
    auto& compiled = artifact.at("compiledProject");
    std::vector<std::string> locales;
    for (const auto& locale : compiled.at("localization").at("locales").array_range())
        locales.push_back(locale.at("locale").as<std::string>());
    for (const auto& id : recordings) {
        if (cancelled && cancelled())
            return;
        const auto path = authoring::speech_sidecar_path(id);
        const auto owner = "/speech/" + id;
        const auto overlay = working ? working->overlays.find(path)
                                     : std::map<std::string, std::string>::const_iterator{};
        const bool has_overlay = working && overlay != working->overlays.end();
        if (!revisions.contains(path) || revisions.at(path) == "absent" ||
            (working && !has_overlay && working->deletions.contains(path)))
            throw PreparationError("speech.sidecar.missing", owner,
                                   "The Asset declares a Speech Sidecar, but " + path +
                                       " does not exist.");
        const auto bytes = has_overlay
                               ? overlay->second
                               : read_bytes(checked_source(root, path), 256ull * 1024 * 1024);
        if (!authoring::source_revision_matches(bytes, revisions.at(path).as<std::string>()))
            throw PreparationError("runtime-artifact.physical-source.stale", owner,
                                   "The Speech Sidecar changed after admission.");
        const auto parsed = authoring::parse_speech_sidecar(bytes);
        if (!parsed.sidecar)
            throw PreparationError("speech.sidecar.invalid", owner,
                                   parsed.diagnostics.front().message);
        const auto source =
            project.at("assets").at(id).at("data").at("source").at("path").as<std::string>();
        const auto prepared = authoring::prepare_speech(
            speech_project, id, *parsed.sidecar, revisions.at(source).as<std::string>(), locales);
        for (const auto& issue : prepared.diagnostics) {
            if (issue.severity == "error")
                throw PreparationError(issue.code, issue.path, issue.message);
            artifact["diagnostics"].push_back(diagnostic(issue.code, issue.severity, issue.path,
                                                         issue.message + " The track is omitted.",
                                                         "Assets"));
        }
        if (!prepared.speech)
            continue;
        const auto encoded = core::encode_prepared_speech(*prepared.speech);
        if (!encoded)
            throw PreparationError("speech.prepared_invalid", owner,
                                   "The timing of this recording is too large to package.");
        const std::string_view payload(reinterpret_cast<const char*>(encoded.value().data()),
                                       encoded.value().size());
        const auto hash = sha256(payload);
        Json file = Json::object({{"source", runtime_path_to_utf8(stage_content_file(
                                                 output_root, "speech", payload, hash))},
                                  {"packagePath", core::prepared_speech_path(id)},
                                  {"storage", "compressed"},
                                  {"expectedSha256", hash}});
        artifact["packageOptions"]["fileEntries"].push_back(file);
        file["kind"] = "prepared-speech";
        file["assetId"] = id;
        artifact["fileEntries"].push_back(std::move(file));
        for (auto& asset : compiled.at("resources").at("assets").array_range())
            if (asset.at("id") == id)
                asset["speechTiming"] = true;
        auto& count = artifact["manifestPreview"]["entryCount"];
        count = count.as<std::size_t>() + 1;
        artifact["manifestPreview"]["assetCount"] = artifact["fileEntries"].size();
    }
    artifact["gameplayJson"] = json_access::dump(compiled);
}

// The compiler records missing higher-priority Project include candidates
// as negative dependencies. They must remain absent, not be admitted or
// packaged as physical files. A new candidate or an unsafe traversal would
// change include resolution and invalidate the compiled output.
void check_absent_shader_dependency(const fs::path& root, const Json& revisions,
                                    const std::string& relative,
                                    const WorkingRuntimePhysicalInputs* working)
{
    if (!relative.starts_with("shaders/") || !safe_relative(relative))
        throw PreparationError("runtime-artifact.physical-source.unsafe", "/sourceRevisions",
                               "Unsafe shader include candidate: '" + relative + "'.");
    const auto stale = [&] {
        throw PreparationError("runtime-artifact.shader-source-revision-stale", "/materials",
                               "Shader include candidate changed while compiling: '" + relative +
                                   "'.");
    };
    if (revisions.contains(relative) && revisions.at(relative) != "absent")
        stale();
    if (working) {
        if (working->overlays.contains(relative))
            stale();
        if (working->deletions.contains(relative))
            return;
    }
    auto cursor = root;
    for (const auto& part : runtime_path_from_utf8(relative)) {
        cursor /= part;
        std::error_code ec;
        const auto status = fs::symlink_status(cursor, ec);
        if (status.type() == fs::file_type::not_found &&
            (!ec || ec == std::errc::no_such_file_or_directory))
            return;
        if (ec || !fs::is_directory(status))
            stale();
    }
    stale();
}

[[nodiscard]] std::string relative_source(const fs::path& root, const std::string& value)
{
    const auto path = runtime_path_from_utf8(value);
    if (!path.is_absolute()) {
        if (safe_relative(value))
            return value;
    } else {
        fs::path source_for_containment = path;
#if defined(__APPLE__)
        // macOS exposes /var and /tmp through system-owned /private aliases.
        // Resolve only those verified aliases; checked_source still rejects
        // symlinks anywhere below the canonical Project root.
        const auto first = std::next(path.begin());
        if (first != path.end() && (*first == "var" || *first == "tmp")) {
            const auto alias = path.root_path() / *first;
            std::error_code ec;
            if (fs::is_symlink(fs::symlink_status(alias, ec)) && !ec) {
                const auto canonical_alias = fs::canonical(alias, ec);
                if (!ec && canonical_alias == path.root_path() / "private" / *first)
                    source_for_containment = canonical_alias / path.lexically_relative(alias);
            }
        }
#endif
        const auto relative = source_for_containment.lexically_relative(root);
        if (!relative.empty() && relative != "." && *relative.begin() != fs::path("..") &&
            safe_relative(runtime_path_to_utf8(relative)))
            return runtime_path_to_utf8(relative);
        // Windows may serialize an absolute Project source through an 8.3
        // alias (RUNNER~1) while fs::canonical(root) expands that alias. The
        // paths still refer to the same file, even though lexical comparison
        // fails. Reject symlink components BEFORE resolving the alias so a
        // source cannot be admitted through a link inside or outside root.
        for (auto cursor = path;;) {
            std::error_code ec;
            if (fs::is_symlink(fs::symlink_status(cursor, ec)))
                throw PreparationError("runtime-artifact.physical-source.unsafe",
                                       "/artifact/fileEntries",
                                       "Project source contains a symlink: '" + value + "'.");
            const auto parent = cursor.parent_path();
            if (parent.empty() || parent == cursor)
                break;
            cursor = parent;
        }
        std::error_code ec;
        const auto canonical = fs::canonical(path, ec);
        if (!ec) {
            const auto resolved = canonical.lexically_relative(root);
            if (!resolved.empty() && resolved != "." && *resolved.begin() != fs::path("..") &&
                safe_relative(runtime_path_to_utf8(resolved)))
                return runtime_path_to_utf8(resolved);
        }
    }
    throw PreparationError("runtime-artifact.physical-source.unsafe", "/artifact/fileEntries",
                           "Runtime source is outside the admitted Project: '" + value + "'.");
}

[[nodiscard]] bool valid_utf8(std::string_view bytes)
{
    for (std::size_t i = 0; i < bytes.size();) {
        const auto lead = static_cast<unsigned char>(bytes[i++]);
        if (lead < 0x80)
            continue;
        const unsigned length = lead >= 0xc2 && lead <= 0xdf   ? 1
                                : lead >= 0xe0 && lead <= 0xef ? 2
                                : lead >= 0xf0 && lead <= 0xf4 ? 3
                                                               : 0;
        if (!length || i + length > bytes.size())
            return false;
        unsigned code = lead & (length == 1 ? 0x1f : length == 2 ? 0x0f : 0x07);
        for (unsigned j = 0; j < length; ++j) {
            const auto continuation = static_cast<unsigned char>(bytes[i++]);
            if ((continuation & 0xc0) != 0x80)
                return false;
            code = (code << 6) | (continuation & 0x3f);
        }
        if ((length == 1 && code < 0x80) || (length == 2 && code < 0x800) ||
            (length == 3 && code < 0x10000) || code > 0x10ffff ||
            (code >= 0xd800 && code <= 0xdfff) || (code >= 0x7f && code <= 0x9f))
            return false;
    }
    return true;
}

void prepare_notices(Json& artifact, const Json& project, const Json& revisions,
                     const fs::path& root)
{
    // Keep the ordering of authored notices and attached Asset notices stable
    // regardless of the filesystem's enumeration order.
    std::map<std::string, std::pair<std::string, bool>> notices;
    const auto add = [&](const Json& notice) {
        const auto path = notice.at("path").as<std::string>();
        const auto extension = runtime_path_to_utf8(runtime_path_from_utf8(path).extension());
        std::string lower = extension;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (!safe_relative(path) || (lower != ".txt" && lower != ".md"))
            throw PreparationError("runtime-package.distribution-notice.invalid",
                                   "/settings/distributionNotices",
                                   "Invalid distribution notice path: '" + path + "'.");
        const auto name = json_access::value_or(notice, "displayName", std::string{});
        const auto found = notices.find(path);
        if (found != notices.end() && found->second.second && !name.empty() &&
            found->second.first != name)
            throw PreparationError("runtime-package.distribution-notice.invalid",
                                   "/settings/distributionNotices",
                                   "Conflicting distribution notice names: '" + path + "'.");
        if (found == notices.end() || (!found->second.second && !name.empty()))
            notices[path] = {
                name.empty() ? runtime_path_to_utf8(runtime_path_from_utf8(path).filename()) : name,
                !name.empty()};
    };
    const auto& settings = project.at("settings");
    const Json notices_array = settings.contains("distributionNotices")
                                   ? settings.at("distributionNotices")
                                   : Json(Json::array());
    for (const auto& notice : notices_array.array_range())
        add(notice);
    const auto add_asset_notices = [&](const Json& entry) {
        const auto id = entry.at("assetId").as<std::string>();
        if (!project.at("assets").contains(id))
            return;
        const auto& asset = project.at("assets").at(id).at("data");
        const Json attachments =
            asset.contains("attachments") ? asset.at("attachments") : Json(Json::array());
        for (const auto& attachment : attachments.array_range())
            if (json_access::value_or(attachment, "purpose", std::string("")) ==
                "distribution-notice")
                add(attachment);
    };
    for (const auto& entry : artifact.at("fileEntries").array_range())
        if (entry.at("kind") != "script-source" && entry.at("kind") != "shader-source")
            add_asset_notices(entry);
    if (artifact.contains("videoInputs"))
        for (const auto& entry : artifact.at("videoInputs").array_range())
            add_asset_notices(entry);
    if (notices.size() > 512)
        throw PreparationError("runtime-package.distribution-notice.invalid",
                               "/settings/distributionNotices",
                               "Distribution notices exceed the runtime 512-entry limit.");
    Json index = Json::array();
    for (const auto& [relative, name] : notices) {
        const auto path = checked_source(root, relative);
        const auto bytes = read_bytes(path, 1024 * 1024);
        if (bytes.empty() || !valid_utf8(bytes) ||
            std::any_of(bytes.begin(), bytes.end(), [](unsigned char ch) {
                return (ch < 32 && ch != 9 && ch != 10 && ch != 13) || ch == 127;
            }))
            throw PreparationError(
                "runtime-package.distribution-notice.invalid", "/settings/distributionNotices",
                "Distribution notice is empty or invalid UTF-8/text: '" + relative + "'.");
        const auto revision = check_revision(root, revisions, relative, 1024 * 1024);
        const auto package_path = "licenses/" + relative;
        artifact["packageOptions"]["fileEntries"].push_back(
            Json::object({{"source", runtime_path_to_utf8(path)},
                          {"packagePath", package_path},
                          {"storage", "stored"},
                          {"expectedSha256", revision}}));
        index.push_back(Json::object({{"path", package_path},
                                      {"source", relative},
                                      {"displayName", name.first},
                                      {"contentHash", revision}}));
    }
    auto& text = artifact["packageOptions"]["textEntries"];
    text.erase(std::remove_if(text.array_range().begin(), text.array_range().end(),
                              [](const Json& item) {
                                  return json_access::value_or(item, "packagePath",
                                                               std::string("")) ==
                                         "licenses/index.json";
                              }),
               text.array_range().end());
    text.push_back(Json::object(
        {{"text", json_access::dump(Json::object(
                      {{"schema", "noveltea.project-notices"}, {"notices", std::move(index)}}))},
         {"packagePath", "licenses/index.json"},
         {"storage", "compressed"}}));
    artifact["manifestPreview"]["entryCount"] =
        artifact["manifestPreview"]["entryCount"].as<std::size_t>() + notices.size();
}

[[nodiscard]] Json implicit_uniform_default(const std::string& type)
{
    if (type == "bool")
        return false;
    if (type == "curve" || type == "gradient")
        return core::default_material_lut_json(type);
    if (type == "float" || type == "int")
        return 0;
    if (type == "vec2")
        return Json::array({0, 0});
    if (type == "vec3")
        return Json::array({0, 0, 0});
    return Json::array({0, 0, 0, 0});
}

void reconcile_shader_reflections(Json& metadata, const Json& project,
                                  const std::string& material_id, const Json& effective,
                                  const ShaderSourceProgramCompileResult& compiled)
{
    std::map<std::string, ShaderReflectedInput> reflected;
    const std::set<std::string> predefined{
        "u_viewRect", "u_viewTexel", "u_alphaRef4", "u_model",   "u_modelView", "u_modelViewProj",
        "u_view",     "u_proj",      "u_viewProj",  "u_invView", "u_invProj",   "u_invViewProj"};
    for (const auto& output : compiled.outputs)
        for (const auto& input : output.reflected_inputs) {
            if (input.kind == ShaderReflectedInputKind::Uniform && predefined.contains(input.name))
                continue;
            const auto found = reflected.find(input.name);
            if (found != reflected.end()) {
                const auto& previous = found->second;
                if (previous.kind != input.kind || previous.type != input.type ||
                    previous.array_size != input.array_size ||
                    (input.kind == ShaderReflectedInputKind::SampledImage &&
                     (previous.register_index != input.register_index ||
                      previous.register_count != input.register_count)))
                    throw PreparationError(
                        "runtime-artifact.shader-reflection.conflict", "/materials/" + material_id,
                        "Shader has conflicting reflected declarations for '" + input.name + "'.");
            } else {
                reflected.emplace(input.name, input);
            }
        }
    const auto registry = json_access::parse(noveltea::authoring::material_registry_json).value();
    const Json* role = nullptr;
    for (const auto& available : registry.at("roles").array_range())
        if (available.at("id") == effective.at("role")) {
            role = &available;
            break;
        }
    if (!role)
        throw PreparationError("runtime-artifact.shader-reflection.role",
                               "/materials/" + material_id,
                               "Reflected Material has an unknown renderer role.");
    // A custom MToon surface may omit inputs which its built-in outline
    // still consumes. Retain the preset bindings independently of surface
    // reflection so the outline never reads stale uniforms or samplers.
    for (const auto& preset : registry.at("presets").array_range()) {
        if (preset.at("id") != "engine-3d-mtoon" ||
            preset.at("contractIdentity") != effective.at("interfaceContract"))
            continue;
        for (const auto& [name, parameter] : preset.at("defaultParameters").object_range()) {
            (void)parameter;
            reflected.try_emplace(
                name, ShaderReflectedInput{
                          .name = name, .kind = ShaderReflectedInputKind::Uniform, .type = "vec4"});
        }
        const auto& capabilities = preset.at("capabilities").at("samplers");
        for (const auto& slot : role->at("reservedInterface").at("samplers").array_range()) {
            if (slot.contains("alternativeTo"))
                continue;
            const auto name = slot.at("name").as<std::string>();
            if (json_access::value_or(capabilities, name, std::string("disabled")) == "disabled")
                continue;
            reflected.try_emplace(
                name, ShaderReflectedInput{.name = name,
                                           .kind = ShaderReflectedInputKind::SampledImage,
                                           .type = "texture2d",
                                           .register_index = slot.at("stage").as<std::uint16_t>(),
                                           .register_count = 1});
        }
        break;
    }
    const auto shader_id = metadata.at("materials").at(material_id).at("shader").as<std::string>();
    auto& shader = metadata["shaders"][shader_id];
    auto& material = metadata["materials"][material_id];
    shader["uniforms"] = Json::object();
    shader["samplers"] = Json::object();
    material["uniforms"] = Json::object();
    material["textures"] = Json::object();
    for (const auto& [name, input] : reflected) {
        if (input.kind == ShaderReflectedInputKind::Uniform &&
            std::ranges::any_of(role->at("reservedInterface").at("rendererUniforms").array_range(),
                                [&](const auto& slot) { return slot.at("name") == name; }))
            continue;
        if (input.array_size != 1 ||
            (input.kind == ShaderReflectedInputKind::Uniform && input.type != "vec4"))
            throw PreparationError("runtime-artifact.shader-reflection.unsupported",
                                   "/materials/" + material_id,
                                   "Shader input '" + name + "' has an unsupported reflected ABI.");
        if (input.kind == ShaderReflectedInputKind::SampledImage) {
            Json binding = nullptr;
            bool renderer_owned = false;
            for (const auto& sampler : role->at("reservedInterface").at("samplers").array_range()) {
                if (sampler.at("name") != name)
                    continue;
                renderer_owned = json_access::value_or(sampler, "sourceOwnership",
                                                       std::string("")) == "renderer";
                if (sampler.contains("semantic") && sampler.at("semantic").is_string() &&
                    (sampler.at("semantic") == "engine.hotspot_image" ||
                     sampler.at("semantic") == "engine.hotspot_mask" ||
                     sampler.at("semantic") == "engine.transition_source" ||
                     sampler.at("semantic") == "engine.transition_target"))
                    binding = sampler.at("semantic");
                break;
            }
            const auto& authored = effective.at("authoredTextures");
            if (authored.contains(name) && authored.at(name).is_object() &&
                authored.at(name).contains("binding"))
                binding = authored.at(name).at("binding");
            shader["samplers"][name] = Json::object(
                {{"type", "texture2d"}, {"stage", input.register_index}, {"binding", binding}});
            if (!effective.at("textures").contains(name))
                continue;
            const auto& texture = effective.at("textures").at(name);
            Json entry = Json::object(
                {{"address", texture.at("address")}, {"filter", texture.at("filter")}});
            if (texture.contains("source")) {
                const auto& source = texture.at("source");
                entry["colorSpace"] = texture.at("colorSpace");
                entry["alphaInterpretation"] = texture.at("alphaInterpretation");
                if (source.contains("$ref")) {
                    const auto id = source.at("$ref").at("id").as<std::string>();
                    if (!project.at("assets").contains(id))
                        throw PreparationError(
                            "runtime-artifact.shader-texture.missing", "/materials/" + material_id,
                            "Reflected texture has a missing Asset: '" + id + "'.");
                    const auto& asset = project.at("assets").at(id).at("data");
                    entry["source"] = "project:/" + asset.at("source").at("path").as<std::string>();
                    if (entry["filter"] == "inherit" &&
                        json_access::value_or(asset, "kind", std::string("")) == "image")
                        entry["filter"] = json_access::value_or(asset, "sampling",
                                                                std::string("linear")) == "nearest"
                                              ? "nearest"
                                              : "linear";
                } else if (source.contains("alias"))
                    entry["source"] = "alias:" + source.at("alias").as<std::string>();
                else if (source.contains("uri"))
                    entry["source"] = source.at("uri");
            }
            if (entry.contains("source") || renderer_owned)
                material["textures"][name] = std::move(entry);
            continue;
        }
        const auto& parameters = effective.at("parameters");
        const Json parameter =
            parameters.contains(name) ? parameters.at(name) : Json(Json::object());
        const std::string type = json_access::value_or(parameter, "type", std::string("vec4"));
        Json declaration = Json::object({{"type", type}});
        if (parameter.contains("binding") && !parameter.at("binding").is_null())
            declaration["binding"] = parameter.at("binding");
        else
            declaration["default"] = parameter.contains("value") && !parameter.at("value").is_null()
                                         ? parameter.at("value")
                                         : implicit_uniform_default(type);
        if (parameter.contains("editor") && parameter.at("editor").is_object()) {
            const auto& editor = parameter.at("editor");
            if (editor.contains("range") && editor.at("range").is_array())
                declaration["range"] = editor.at("range");
            if (editor.contains("label") && editor.at("label").is_string() &&
                !editor.at("label").as<std::string>().empty())
                declaration["editor"] = Json::object({{"label", editor.at("label")}});
        }
        shader["uniforms"][name] = declaration;
        if (!declaration.contains("binding") && effective.at("authoredParameters").contains(name)) {
            const auto& authored = effective.at("authoredParameters").at(name);
            if (authored.contains("value") && !authored.at("value").is_null())
                material["uniforms"][name] = authored.at("value");
        }
    }
}

void compile_shader_metadata(Json& metadata, const Json& admitted, const fs::path& root,
                             const fs::path& cache_root, const fs::path& output_root,
                             const std::vector<std::string>& variants,
                             const std::function<bool()>& cancelled,
                             const std::function<void(const std::string&)>& dependency,
                             const WorkingRuntimePhysicalInputs* working = nullptr)
{
    const auto& effective = admitted.at("materialEffectiveInputs");
    {
        std::vector<ShaderCompileDiagnostic> variant_errors;
        ShaderCompileOptions options;
        options.project_root = root;
        options.output_root = output_root;
        options.cache_root = cache_root;
        if (working) {
            for (const auto& [path, bytes] : working->overlays)
                if (path.starts_with("shaders/"))
                    options.source_overlays.emplace(path, bytes);
            for (const auto& path : working->deletions)
                if (path.starts_with("shaders/") && !options.source_overlays.contains(path))
                    options.deleted_sources.insert(path);
        }
        options.variants = shader_compile_variants_from_names(variants, &variant_errors);
        if (!variant_errors.empty() || options.variants.size() != variants.size())
            throw PreparationError("runtime-artifact.shader-compiler.failed", "/shaders",
                                   "Runtime export requests an unsupported shader variant.");
        ShaderCompilerService compiler;
        for (const auto& [material_id, value] : effective.object_range()) {
            if (!metadata.at("materials").contains(material_id))
                continue; // Export projection excluded this declaration.
            if (!json_access::value_or(value, "custom", false))
                continue;
            if (cancelled && cancelled())
                throw PreparationError("runtime-artifact.preparation.cancelled", "/",
                                       "Runtime preparation cancelled before shader compilation.");
            const auto shader_id =
                metadata.at("materials").at(material_id).at("shader").as<std::string>();
            auto& shader = metadata["shaders"][shader_id];
            const auto& sources = value.at("shader");
            const bool dual_mode_custom_fragment =
                json_access::value_or(value, "customFragment", false) &&
                json_access::value_or(value, "shaderOutput", std::string_view{}) ==
                    "sdr-and-linear-hdr";
            ShaderSourceProgramRequest request{
                .vertex_source = sources.at("vertexSource").as<std::string>(),
                .fragment_source = sources.at("fragmentSource").as<std::string>(),
                .varying_definition = sources.at("varyingDefinition").as<std::string>(),
                .interface_contract = value.at("interfaceContract").as<std::string>(),
                .interface_fingerprint = value.at("interfaceFingerprint").as<std::string>(),
                .shader_output = dual_mode_custom_fragment ? MaterialShaderOutput::SdrAndLinearHdr
                                                           : MaterialShaderOutput::Sdr,
                .parameter_lut = json_access::value_or(value, "parameterLut", false)};
            auto compiled = compiler.compile_source_program(request, options);
            if (!compiled.success()) {
                const auto message = compiled.diagnostics.empty()
                                         ? "Shader compilation failed."
                                         : compiled.diagnostics.front().message;
                throw PreparationError("runtime-artifact.shader-compiler.failed", "/shaders",
                                       "Material '" + material_id + "': " + message);
            }
            reconcile_shader_reflections(metadata, admitted.at("project"), material_id, value,
                                         compiled);
            std::set<std::pair<std::string, std::string>> seen;
            for (const auto& output : compiled.outputs) {
                const auto stage = output.stage == ShaderStage::Vertex ? "vertex" : "fragment";
                if (!seen.emplace(stage, output.variant).second ||
                    std::find(variants.begin(), variants.end(), output.variant) == variants.end() ||
                    output.source_identity != (stage == std::string_view("vertex")
                                                   ? request.vertex_source
                                                   : request.fragment_source))
                    throw PreparationError("runtime-artifact.shader-output-invalid", "/materials",
                                           "Native compiler returned an unexpected shader output.");
                for (const auto& revision : output.dependency_revisions) {
                    if (!revision.identity.starts_with("project:/"))
                        continue;
                    const auto relative = revision.identity.substr(9);
                    if (revision.content_hash == "absent") {
                        check_absent_shader_dependency(root, admitted.at("sourceRevisions"),
                                                       relative, working);
                        continue;
                    }
                    const auto actual = check_revision(root, admitted.at("sourceRevisions"),
                                                       relative, 256ull * 1024 * 1024, working);
                    if (actual != revision.content_hash)
                        throw PreparationError("runtime-artifact.shader-source-revision-stale",
                                               "/materials",
                                               "Shader source changed while compiling.");
                    if (dependency)
                        dependency(relative);
                }
                if (!fs::is_regular_file(output.output_path) ||
                    sha256(read_bytes(output.output_path, 64 * 1024 * 1024)) != output.byte_hash)
                    throw PreparationError(
                        "runtime-artifact.shader-output-invalid", "/materials",
                        "Native shader binary does not match its compiler digest.");
                shader["stages"][stage]["compiled"][output.variant] =
                    Json::object({{"runtimePath", output.runtime_path},
                                  {"byteHash", output.byte_hash},
                                  {"byteSize", output.byte_size}});
            }
            for (const auto* stage : {"vertex", "fragment"})
                for (const auto& variant : variants)
                    if (!seen.contains({stage, variant}))
                        throw PreparationError("runtime-artifact.shader-output-missing",
                                               "/materials",
                                               "Native shader compilation is incomplete.");
        }
    }
}

void prepare_shaders(Json& artifact, const Json& admitted, const fs::path& root,
                     const std::function<bool()>& cancelled,
                     const WorkingRuntimePhysicalInputs* working)
{
    if (!artifact.contains("shaderMaterialMetadata"))
        return;
    auto& metadata = artifact["shaderMaterialMetadata"];
    const auto& profile = artifact.at("profile");
    const auto variants = profile.at("shaderVariants").as<std::vector<std::string>>();
    std::set<std::string> packaged_sources;
    for (const auto& entry : artifact.at("fileEntries").array_range())
        packaged_sources.insert(entry.at("packagePath").as<std::string>());
    const auto& output = working ? working->cache_root : root;
    if (json_access::value_or(profile, "compileShadersBeforeExport", true))
        compile_shader_metadata(
            metadata, admitted, root, output / ".noveltea/cache", output / ".noveltea/build",
            variants, cancelled,
            [&](const std::string& relative) {
                if (json_access::value_or(profile, "stripShaderSources", true) ||
                    !packaged_sources.insert(relative).second)
                    return;
                const auto source =
                    runtime_path_to_utf8(working && working->overlays.contains(relative)
                                             ? root / runtime_path_from_utf8(relative)
                                             : checked_source(root, relative));
                artifact["fileEntries"].push_back(Json::object({{"source", source},
                                                                {"packagePath", relative},
                                                                {"storage", "auto"},
                                                                {"assetId", "source:" + relative},
                                                                {"kind", "shader-source"}}));
                artifact["packageOptions"]["fileEntries"].push_back(Json::object(
                    {{"source", source}, {"packagePath", relative}, {"storage", "auto"}}));
                artifact["manifestPreview"]["entryCount"] =
                    artifact["manifestPreview"]["entryCount"].as<std::size_t>() + 1;
                artifact["manifestPreview"]["assetCount"] = artifact["fileEntries"].size();
            },
            working);
    std::set<std::string> required;
    for (const auto& [id, shader] : metadata.at("shaders").object_range()) {
        (void)id;
        for (const auto& [stage, value] : shader.at("stages").object_range()) {
            (void)stage;
            for (const auto& variant : variants) {
                if (value.at("compiled").contains(variant)) {
                    const auto& path = value.at("compiled").at(variant).at("runtimePath");
                    if (path.as<std::string>().starts_with("project:/"))
                        required.insert(path.as<std::string>().substr(9));
                }
            }
        }
    }
    Json binaries = Json::array();
    for (const auto& path : required)
        binaries.push_back(path);
    artifact["shaderMaterialMetadata"] = metadata;
    artifact["packageOptions"]["shaderMaterialMetadata"] = metadata;
    Json material_interfaces = Json::array();
    for (const auto& [id, material] : metadata.at("materials").object_range()) {
        const auto& shader = metadata.at("shaders").at(material.at("shader").as<std::string>());
        Json parameters = Json::array();
        for (const auto& [name, uniform] : shader.at("uniforms").object_range())
            parameters.push_back(Json::object(
                {{"name", name},
                 {"type", uniform.at("type")},
                 {"rendererBinding",
                  uniform.contains("binding") ? uniform.at("binding") : Json::null()}}));
        Json interface = Json::object(
            {{"id", id}, {"role", material.at("role")}, {"parameters", std::move(parameters)}});
        if (material.at("role") == "engine-3d") {
            interface["modelTextureChannels"] = Json::array();
            for (const auto channel : core::model_texture_channels) {
                const std::string name(core::model_texture_channel_name(channel));
                if (shader.at("samplers").contains("s_" + name))
                    interface["modelTextureChannels"].push_back(name);
            }
        }
        const auto& admitted_interfaces =
            artifact.at("compiledProject").at("resources").at("materialInterfaces");
        const auto admitted = std::find_if(
            admitted_interfaces.array_range().begin(), admitted_interfaces.array_range().end(),
            [&](const Json& candidate) { return candidate.at("id") == id; });
        if (admitted != admitted_interfaces.array_range().end() &&
            admitted->contains("textureAssets"))
            interface["textureAssets"] = admitted->at("textureAssets");
        if (admitted != admitted_interfaces.array_range().end() &&
            json_access::value_or(*admitted, "requiresModelVrm", false))
            interface["requiresModelVrm"] = true;
        if (admitted != admitted_interfaces.array_range().end() &&
            admitted->contains("shaderOutput"))
            interface["shaderOutput"] = admitted->at("shaderOutput");
        material_interfaces.push_back(std::move(interface));
    }
    artifact["compiledProject"]["resources"]["materialInterfaces"] = std::move(material_interfaces);
    artifact["gameplayJson"] = json_access::dump(artifact["compiledProject"]);
    artifact["requiredShaderBinaryPaths"] = binaries;
    artifact["packageOptions"]["requiredShaderBinaryPaths"] = binaries;
    artifact["manifestPreview"]["requiredShaderBinaryPaths"] = binaries;
    artifact["manifestPreview"]["entryCount"] =
        artifact["manifestPreview"]["entryCount"].as<std::size_t>() + binaries.size();
    if (!variants.empty())
        artifact["packageOptions"]["shaderAssetRoot"] =
            runtime_path_to_utf8(output / ".noveltea/build");
}
} // namespace

void prepare_native_shader_metadata(Json& metadata, const Json& project,
                                    const Json& effective_materials, const Json& revisions,
                                    const fs::path& pinned_root, const fs::path& cache_root,
                                    const fs::path& output_root,
                                    const std::vector<std::string>& variants,
                                    const std::function<bool()>& cancelled)
{
    const Json admitted = Json::object({{"project", project},
                                        {"materialEffectiveInputs", effective_materials},
                                        {"sourceRevisions", revisions}});
    compile_shader_metadata(metadata, admitted, pinned_root, cache_root, output_root, variants,
                            cancelled, {});
}

Json prepare_editor_models(const Json& request)
{
    const auto root_text = request.at("projectRoot").as<std::string>();
    const auto root = fs::canonical(fs::path(std::u8string(root_text.begin(), root_text.end())));
    const auto& project = request.at("project");
    const auto& revisions = request.at("sourceRevisions");
    auto lower = pinned_model_attachment_lowerer(project, root, revisions);
    Json resolved = Json::array();
    for (const auto& attachment : request.at("attachments").array_range())
        resolved.push_back(lower(attachment, "/model"));
    Json entries = Json::array();
    for (const auto& [id, record] : project.at("assets").object_range()) {
        if (record.at("data").at("kind") != "model")
            continue;
        if (!core::AssetId::create(id))
            throw std::runtime_error("Invalid Model Asset ID.");
        entries.push_back(Json::object(
            {{"kind", "model"}, {"assetId", id}, {"packagePath", core::prepared_model_path(id)}}));
    }
    Json artifact =
        Json::object({{"fileEntries", entries},
                      {"packageOptions", Json::object({{"fileEntries", entries}})},
                      {"manifestPreview", Json::object({{"entryCount", entries.size()}})}});
    prepare_runtime_models(artifact, project, revisions, root, {});
    return Json::object(
        {{"attachments", std::move(resolved)}, {"files", std::move(artifact["fileEntries"])}});
}

Json prepare_native_runtime_physical(const Json& assembled, const Json& admitted,
                                     const std::string& project_root,
                                     const std::function<bool()>& cancelled,
                                     const WorkingRuntimePhysicalInputs* working)
{
    Json diagnostics = Json::array();
    const auto stopped = [&]() { return cancelled && cancelled(); };
    const auto cancelled_result = [&]() -> Json {
        return Json::object(
            {{"status", "cancelled"},
             {"diagnostics",
              Json::array({diagnostic("runtime-artifact.preparation.cancelled", "warning", "/",
                                      "Runtime artifact preparation was cancelled.",
                                      "Runtime package readiness")})}});
    };
    if (stopped())
        return cancelled_result();
    try {
        if (!assembled.is_object() ||
            json_access::value_or(assembled, "schema", std::string("")) !=
                "noveltea.prepared-runtime-artifact" ||
            !admitted.is_object() || !admitted.contains("sourceRevisions") ||
            !admitted.contains("project") || project_root.empty())
            throw PreparationError(
                "runtime-artifact.physical-source.unpinned", "/artifact",
                "Physical preparation requires a complete pinned native Project.");
        const fs::path root =
            fs::canonical(fs::path(std::u8string(project_root.begin(), project_root.end())));
        if (working &&
            (!working->cache_root.is_absolute() || !fs::is_directory(working->cache_root) ||
             fs::canonical(working->cache_root) != working->cache_root ||
             working->cache_root == root))
            throw PreparationError("runtime-artifact.physical-source.unsafe", "/artifact",
                                   "Working preparation requires a separate private cache.");
        const auto& output_root = working ? working->cache_root : root;
        RuntimePreparationTimer timer(RuntimePreparationMetric::runtimePhysicalCopyMicros);
        Json artifact = assembled;
        const auto& revisions = admitted.at("sourceRevisions");
        timer.next(RuntimePreparationMetric::runtimePhysicalInitialProofMicros);
        const bool pin_sources = working && working->pin_source;
        if (!pin_sources)
            for (const auto& entry : artifact.at("fileEntries").array_range()) {
                if (entry.at("kind") == "prepared-media")
                    continue;
                const auto relative = relative_source(root, entry.at("source").as<std::string>());
                (void)check_revision(root, revisions, relative,
                                     entry.at("kind") == "video" ? 512ull * 1024 * 1024
                                                                 : 256ull * 1024 * 1024,
                                     working);
            }
        timer.next(RuntimePreparationMetric::runtimePhysicalShadersMicros);
        prepare_shaders(artifact, admitted, root, cancelled, working);
        if (stopped())
            return cancelled_result();
        timer.next(RuntimePreparationMetric::runtimePhysicalModelsMicros);
        prepare_runtime_models(artifact, admitted.at("project"), revisions, root, cancelled,
                               output_root, working);
        if (stopped())
            return cancelled_result();
        timer.next(RuntimePreparationMetric::runtimePhysicalMediaMicros);
        const fs::path media_cache_root =
            working ? (working->share_verified_media_cache ? root : output_root) : root;
        const fs::path media_read_cache_root =
            (working && !working->share_verified_media_cache) ? root : fs::path{};
        std::vector<PreparedMediaLease> media_leases;
        MediaPreparationOptions media_options;
        media_options.cache_only = working && working->defer_unready_videos;
        const unsigned effective_working_height =
            (working && !working->export_quality_video) ? resolve_working_video_height() : 0;
        prepare_native_runtime_media(artifact, admitted.at("project"), revisions, root, cancelled,
                                     media_cache_root, media_read_cache_root, {}, std::nullopt,
                                     &media_leases, effective_working_height, media_options);
        if (stopped())
            return cancelled_result();
        prepare_runtime_speech(artifact, admitted.at("project"), revisions, root, cancelled,
                               output_root, working);
        if (stopped())
            return cancelled_result();
        timer.next(RuntimePreparationMetric::runtimePhysicalNoticesMicros);
        prepare_notices(artifact, admitted.at("project"), revisions, root);
        if (stopped())
            return cancelled_result();
        timer.next(RuntimePreparationMetric::runtimePhysicalFileProofMicros);
        // The worker pins the very bytes it verifies, rather than reopening
        // a mutable source for staging. The same proof serves both manifests.
        // Model and media preparation still verify the inputs they consume.
        std::map<std::string, std::pair<std::string, std::size_t>> source_proofs;
        const auto prove_source = [&](const std::string& relative, std::uintmax_t limit) {
            if (!pin_sources)
                return check_revision(root, revisions, relative, limit, working);
            if (const auto found = source_proofs.find(relative); found != source_proofs.end()) {
                if (found->second.second > limit)
                    throw PreparationError("runtime-artifact.physical-source.limit",
                                           "/sourceRevisions",
                                           "Working source exceeds the preparation size limit.");
                return found->second.first;
            }
            std::size_t size = 0;
            auto hash = check_revision(root, revisions, relative, limit, working, &size);
            source_proofs.emplace(relative, std::make_pair(hash, size));
            return hash;
        };
        const auto pin_overlay = [&](Json& entry, const std::string& relative) {
            if (!working || pin_sources)
                return;
            const auto overlay = working->overlays.find(relative);
            if (overlay != working->overlays.end())
                entry["source"] = runtime_path_to_utf8(
                    stage_content_file(output_root, "working-text", overlay->second,
                                       entry.at("expectedSha256").as<std::string>()));
        };
        std::set<std::string> prepared_audio;
        for (auto& entry : artifact.at("fileEntries").array_range()) {
            if (entry.at("kind") == "prepared-audio" || entry.at("kind") == "prepared-speech") {
                prepared_audio.insert(entry.at("packagePath").as<std::string>());
                continue;
            }
            if (entry.at("kind") == "prepared-media" || entry.at("kind") == "model" ||
                entry.at("kind") == "prepared-model-image")
                continue;
            const auto relative = relative_source(root, entry.at("source").as<std::string>());
            entry["expectedSha256"] =
                prove_source(relative, entry.at("kind") == "video" ? 512ull * 1024 * 1024
                                                                   : 256ull * 1024 * 1024);
            pin_overlay(entry, relative);
        }
        timer.next(RuntimePreparationMetric::runtimePhysicalPackageProofMicros);
        for (auto& entry : artifact.at("packageOptions").at("fileEntries").array_range()) {
            if (entry.at("packagePath").as<std::string>().starts_with("assets/.prepared-models/")) {
                const auto source = runtime_path_from_utf8(entry.at("source").as<std::string>());
                if (source.parent_path() != output_root / ".noveltea/build/prepared-models" ||
                    fs::is_symlink(fs::symlink_status(source)) ||
                    sha256(read_bytes(source, core::prepared_model_max_artifact_bytes)) !=
                        json_access::value_or(entry, "expectedSha256", std::string{}))
                    throw PreparationError("model.staging_stale", "/artifact/fileEntries",
                                           "Generated Model file changed during preparation.");
            } else if (prepared_audio.contains(entry.at("packagePath").as<std::string>()) ||
                       entry.at("packagePath")
                           .as<std::string>()
                           .starts_with("assets/.prepared-media/")) {
                const auto source = runtime_path_from_utf8(entry.at("source").as<std::string>());
                if (fs::is_symlink(fs::symlink_status(source)) ||
                    sha256(read_bytes(source, 128ull * 1024 * 1024)) !=
                        json_access::value_or(entry, "expectedSha256", std::string{}))
                    throw PreparationError("runtime-artifact.prepared-media.stale",
                                           "/artifact/fileEntries",
                                           "Generated media changed during preparation.");
            } else {
                const auto relative = relative_source(root, entry.at("source").as<std::string>());
                const auto revision = prove_source(relative, 512ull * 1024 * 1024);
                if (entry.contains("expectedSha256") && entry.at("expectedSha256") != revision)
                    throw PreparationError("runtime-artifact.physical-source.stale",
                                           "/artifact/fileEntries",
                                           "Package source has a conflicting pinned revision.");
                entry["expectedSha256"] = revision;
                pin_overlay(entry, relative);
            }
        }
        if (stopped())
            return cancelled_result();
        return Json::object({{"status", "prepared"}, {"artifact", std::move(artifact)}});
    } catch (const NativeCompileDiagnostic& error) {
        if (stopped())
            return cancelled_result();
        diagnostics.push_back(
            diagnostic(error.code, "error", error.path, error.what(), "Runtime package readiness"));
    } catch (const PreparationError& error) {
        if (stopped())
            return cancelled_result();
        diagnostics.push_back(
            diagnostic(error.code, "error", error.path, error.what(), "Runtime package readiness"));
    } catch (const std::exception& error) {
        if (stopped())
            return cancelled_result();
        diagnostics.push_back(diagnostic("runtime-artifact.physical-preparation.failed", "error",
                                         "/artifact", error.what(), "Runtime package readiness"));
    }
    return Json::object({{"status", "blocked"}, {"diagnostics", std::move(diagnostics)}});
}
} // namespace noveltea::cli
