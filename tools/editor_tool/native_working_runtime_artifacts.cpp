#include "native_working_runtime_artifacts.hpp"

#include "native_runtime_artifact.hpp"
#include "native_runtime_asset_references.hpp"
#include "native_runtime_physical.hpp"
#include "pseudo_localization.hpp"
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/shader_binary_integrity.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <random>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::tooling {
namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;

std::string digest(std::string_view bytes)
{
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

bool safe_runtime_path(const std::string& relative)
{
    if (relative.empty() || relative.find_first_of("\\:") != std::string::npos ||
        relative.find('\0') != std::string::npos || relative.starts_with('/') ||
        relative.ends_with('/') || relative.find("//") != std::string::npos)
        return false;
    const fs::path path(relative);
    return path == path.lexically_normal() && !path.has_root_path() &&
           std::ranges::none_of(path, [](const auto& part) {
               return part == "." || part == ".." || part == ".noveltea";
           });
}

void write_bytes(const fs::path& path, std::string_view bytes)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
    if (!file)
        throw std::runtime_error("Cannot stage native runtime bytes.");
}

std::string read_bytes(const fs::path& path)
{
    constexpr auto limit = 512ull * 1024 * 1024;
    if (!fs::is_regular_file(fs::symlink_status(path)) || fs::file_size(path) > limit)
        throw std::runtime_error("Native runtime resource is not a bounded regular file.");
    const auto size = fs::file_size(path);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    std::ifstream file(path, std::ios::binary);
    if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        file.peek() != std::char_traits<char>::eof() || file.bad())
        throw std::runtime_error("Native runtime resource changed during staging.");
    return bytes;
}

void remove_tree(const fs::path& path) noexcept
{
    std::error_code ignored;
    fs::remove_all(path, ignored);
}

Json cancelled_result() { return {{"status", "cancelled"}, {"diagnostics", Json::array()}}; }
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
    const auto temp = fs::canonical(fs::temp_directory_path());
    std::random_device random;
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        auto candidate = temp / ("noveltea-working-runtime-" + std::to_string(random()) + "-" +
                                 std::to_string(random()));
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
    if (const auto found = content_.find(expected); found != content_.end())
        if (const auto retained = found->second.lock())
            return retained;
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
    return {{"status", "blocked"},
            {"diagnostics", Json::array({{{"code", std::move(code)},
                                          {"severity", "error"},
                                          {"path", path},
                                          {"message", std::move(message)},
                                          {"category", "Runtime package readiness"},
                                          {"boundaries", Json::array({"runtime-package"})},
                                          {"ownerPaths", Json::array({path})}}})}};
}

Json WorkingRuntimeArtifacts::acquire(const std::shared_ptr<Entry>& entry)
{
    const auto lease = root_.filename().string() + "-lease-" + std::to_string(++sequence_);
    leases_.emplace(lease, entry);
    return {{"status", "prepared"},
            {"leaseId", lease},
            {"artifactId", root_.filename().string() + "-" + entry->path.filename().string()},
            {"root", entry->path.generic_string()},
            {"manifestPath", (entry->path / "manifest.json").generic_string()},
            {"sourceFingerprint", entry->fingerprint},
            {"diagnostics", entry->diagnostics}};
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
}

bool WorkingRuntimeArtifacts::release(const std::string& lease)
{
    const auto removed = leases_.erase(lease) != 0;
    evict();
    return removed;
}

Json WorkingRuntimeArtifacts::prepare(const Inputs& inputs, const std::function<bool()>& cancelled,
                                      bool& reused)
{
    reused = false;
    const auto stopped = [&] { return cancelled && cancelled(); };
    if (stopped())
        return cancelled_result();
    try {
        // This identity contains only fragment/source digests and the small
        // output profile, never a serialized Project or compiled payload.
        Json key{{"dependencies", inputs.dependency_identity},
                 {"profile", inputs.profile},
                 {"previewLocale", inputs.preview_locale}};
        if (inputs.watch_epoch != 0) {
            for (auto it = entries_.begin(); it != entries_.end(); ++it) {
                if ((*it)->epoch != inputs.watch_epoch || (*it)->key != key)
                    continue;
                auto entry = *it;
                entries_.splice(entries_.begin(), entries_, it);
                if (stopped())
                    return cancelled_result();
                reused = true;
                return acquire(entry);
            }
        }
        ensure_root();
        const auto fingerprint = digest(key.dump());
        const auto assemble = [&](const Json& project, const Json& compiled) {
            return cli::prepare_native_runtime_artifact(
                project, compiled, cli::native_runtime_asset_references(inputs.project),
                inputs.profile, inputs.effective_materials, inputs.project_root.generic_string(),
                nullptr, fingerprint, inputs.preview_locale);
        };
        Json assembled;
        if (inputs.preview_locale == authoring::pseudo_preview_locale) {
            // Pseudo localization is a physical output projection of the
            // retained semantic catalog, not another semantic compilation.
            auto project = inputs.project;
            auto compiled = inputs.compiled;
            auto& localization = project.at("localization");
            const auto source = localization.at("sourceLocale").get<std::string>();
            const auto locale = authoring::pseudo_runtime_locale(source);
            auto definition = localization.at("locales").at(source);
            definition["parentLocale"] = source;
            definition["supported"] = true;
            localization["locales"][locale] = std::move(definition);
            auto& runtime = compiled.at("localization");
            auto& definitions = runtime.at("locales");
            const auto found = std::ranges::find_if(
                definitions, [&](const Json& item) { return item.at("locale") == source; });
            if (found == definitions.end())
                throw std::runtime_error("Pseudo preview source locale was not compiled.");
            auto runtime_definition = *found;
            runtime_definition["locale"] = locale;
            runtime_definition["parentLocale"] = source;
            runtime_definition["supported"] = true;
            std::erase_if(definitions.get_ref<Json::array_t&>(),
                          [&](const Json& item) { return item.at("locale") == locale; });
            definitions.push_back(std::move(runtime_definition));
            auto& catalogs = runtime.at("catalogs");
            const auto catalog = std::ranges::find_if(
                catalogs, [&](const Json& item) { return item.at("locale") == source; });
            if (catalog == catalogs.end())
                throw std::runtime_error("Pseudo preview source catalog was not compiled.");
            auto translated = *catalog;
            translated["locale"] = locale;
            for (auto& entry : translated.at("entries")) {
                const auto transformed = authoring::pseudo_localize_text(
                    entry.at("value").get_ref<const std::string&>());
                entry["value"] = transformed.text;
                if (entry.contains("pattern"))
                    for (auto& node : entry.at("pattern").at("nodes"))
                        if (node.at("kind") == "text")
                            node["text"] = authoring::pseudo_localize_text(
                                               node.at("text").get_ref<const std::string&>())
                                               .text;
                if (entry.contains("dialogueCues"))
                    for (auto& cue : entry.at("dialogueCues")) {
                        auto& offset = cue.at("position").at("offset");
                        offset = transformed.boundary_offsets.at(std::min(
                            offset.get<std::size_t>(), transformed.boundary_offsets.size() - 1));
                    }
            }
            std::erase_if(catalogs.get_ref<Json::array_t&>(),
                          [&](const Json& item) { return item.at("locale") == locale; });
            catalogs.push_back(std::move(translated));
            assembled = assemble(project, compiled);
        } else {
            assembled = assemble(inputs.project, inputs.compiled);
        }
        if (assembled.value("status", "") != "prepared")
            return assembled;
        if (stopped())
            return cancelled_result();
        const Json admitted{{"project", inputs.project},
                            {"sourceRevisions", inputs.revisions},
                            {"materialEffectiveInputs", inputs.effective_materials}};
        const cli::WorkingRuntimePhysicalInputs physical{root_ / "physical", inputs.overlays,
                                                         inputs.deletions};
        auto prepared = cli::prepare_native_runtime_physical(assembled.at("artifact"), admitted,
                                                             inputs.project_root.generic_string(),
                                                             stopped, &physical);
        if (prepared.value("status", "") != "prepared")
            return prepared;
        if (stopped())
            return cancelled_result();
        auto entry = std::make_shared<Entry>();
        entry->path = root_ / "artifacts" / std::to_string(++sequence_);
        entry->key = std::move(key);
        entry->epoch = inputs.watch_epoch;
        entry->fingerprint = fingerprint;
        const auto& artifact = prepared.at("artifact");
        entry->diagnostics = artifact.at("diagnostics");
        if (!fs::create_directory(entry->path))
            throw std::runtime_error("Cannot reserve immutable runtime artifact.");
        fs::create_directory(entry->path / "resources");
        Json files = Json::array();
        std::set<std::string> paths;
        const auto add = [&](const std::string& relative, std::string_view bytes,
                             const std::string& expected) {
            if (!safe_runtime_path(relative) || !paths.insert(relative).second)
                throw std::runtime_error("Invalid or duplicate native runtime resource path.");
            const auto content = pin(bytes, expected);
            const auto path = entry->path / "resources" / relative;
            fs::create_directories(path.parent_path());
            std::error_code error;
            fs::create_hard_link(content->path, path, error);
            if (error)
                fs::copy_file(content->path, path);
            entry->pins.push_back(content);
            files.push_back(
                {{"runtimePath", relative}, {"sha256", expected}, {"byteSize", content->size}});
        };
        const auto& options = artifact.at("packageOptions");
        for (const auto& file : options.at("fileEntries")) {
            if (stopped())
                return cancelled_result();
            const auto bytes = read_bytes(file.at("source").get<std::string>());
            add(file.at("packagePath").get<std::string>(), bytes,
                file.at("expectedSha256").get<std::string>());
        }
        for (const auto& text : options.at("textEntries")) {
            if (stopped())
                return cancelled_result();
            const auto& bytes = text.at("text").get_ref<const std::string&>();
            add(text.at("packagePath").get<std::string>(), bytes, digest(bytes));
        }
        const auto required = artifact.at("requiredShaderBinaryPaths").get<std::set<std::string>>();
        const auto shader_metadata = artifact.value("shaderMaterialMetadata", Json(nullptr));
        const auto shader_revisions = core::shader_binary_revisions(shader_metadata, required);
        if (!shader_revisions)
            throw std::runtime_error("Native runtime shader proof is incomplete.");
        for (const auto& [relative, proof] : *shader_revisions) {
            if (stopped())
                return cancelled_result();
            const auto bytes =
                read_bytes(fs::path(options.at("shaderAssetRoot").get<std::string>()) / relative);
            if (bytes.size() != proof.byte_size)
                throw std::runtime_error("Native runtime shader size changed after preparation.");
            add(relative, bytes, proof.sha256);
        }
        const auto& gameplay = artifact.at("gameplayJson").get_ref<const std::string&>();
        write_bytes(entry->path / "gameplay.json", gameplay);
        Json manifest{{"gameplayPath", "gameplay.json"},
                      {"gameplaySha256", digest(gameplay)},
                      {"gameplayByteSize", gameplay.size()},
                      {"shaderMetadataPath", nullptr},
                      {"files", std::move(files)}};
        if (!shader_metadata.is_null()) {
            const auto bytes = shader_metadata.dump();
            write_bytes(entry->path / "shader-materials.json", bytes);
            manifest["shaderMetadataPath"] = "shader-materials.json";
            manifest["shaderMetadataSha256"] = digest(bytes);
            manifest["shaderMetadataByteSize"] = bytes.size();
        }
        write_bytes(entry->path / "manifest.json", manifest.dump());
        if (stopped())
            return cancelled_result();
        entries_.push_front(entry);
        auto result = acquire(entry);
        evict();
        return result;
    } catch (const std::exception& error) {
        if (stopped())
            return cancelled_result();
        return blocked("native.runtime.prepare", error.what());
    }
}

} // namespace noveltea::tooling
