#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/data_asset_codec.hpp>
#include <noveltea/core/compiled_package_codec.hpp>
#include <noveltea/core/package_export.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/prepared_model_codec.hpp>
#include <noveltea/core/prepared_model_paths.hpp>
#include <noveltea/core/prepared_speech.hpp>
#include <noveltea/core/model_ozz_evaluator.hpp>
#include <noveltea/core/player_profile_repository.hpp>
#include <noveltea/core/editor_playback_expectations.hpp>
#include <noveltea/core/editor_runtime_protocol.hpp>
#include <noveltea/core/typed_save_slot_store.hpp>
#include <noveltea/presentation/runtime_presentation_model.hpp>
#include <noveltea/runtime/running_game.hpp>
#include <noveltea/runtime/runtime_ports.hpp>
#include <noveltea/script/script_runtime.hpp>
#include <noveltea/core/json_access.hpp>
#include <noveltea/assets/region_mask_coverage.hpp>
#include <bimg/decode.h>
#include <bx/allocator.h>
#include <noveltea/render/shader_compiler.hpp>
#include <noveltea/render/material_codec.hpp>

#include "tooling_native.hpp"
#include "font_inspection_tool.hpp"
#include "headless_presentation_runtime.hpp"
#include "tooling_native_c.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <cstdio>
#include <optional>
#include <unordered_map>
#include <sstream>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

extern int noveltea_bimg_texturec_main(int argc, const char** argv);

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
extern char** environ;
#endif

namespace bgfx {
int compileShader(int argc, const char* argv[]);
}

namespace {

using namespace noveltea::core;
using namespace noveltea::core::editor;
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;

std::string filesystem_path_to_utf8(const std::filesystem::path& path)
{
    const auto encoded = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(encoded.data()), encoded.size());
}

std::filesystem::path filesystem_path_from_utf8(std::string_view value)
{
#if defined(_WIN32)
    if (value.empty())
        return {};
    const int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                             static_cast<int>(value.size()), nullptr, 0);
    if (required <= 0)
        return {};
    std::wstring wide(static_cast<std::size_t>(required), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                            static_cast<int>(value.size()), wide.data(), required);
    if (written != required)
        return {};
    return std::filesystem::path(std::move(wide));
#else
    return std::filesystem::path(value);
#endif
}

class HeadlessProjectPresentation final : public noveltea::tooling::HeadlessPresentationRuntime {
public:
    void bind_drop_sources(const CompiledProject& project, std::string_view locale,
                           const noveltea::runtime::ScriptSourcePort& sources,
                           std::optional<std::string> voice_locale = std::nullopt,
                           bool verify_audio_sources = false)
    {
        m_project = &project;
        m_text_locale = std::string(locale);
        m_voice_locale = std::move(voice_locale);
        m_verify_audio_sources = verify_audio_sources;
        m_sources = &sources;
        refresh_image_paths();
    }

    void set_prepared_audio_paths(std::unordered_set<std::string> paths)
    {
        m_package_prepared_audio = std::move(paths);
    }

    void rebind_package(const LoadedCompiledPackage& package)
    {
        m_project = &package.project();
        bind_package(package, m_text_locale);
    }

    [[nodiscard]] ModelPoseInputMap model_pose_inputs(const StageSnapshot& snapshot) const override
    {
        ModelPoseInputMap result;
        for (const auto& stage : snapshot.stages)
            for (const auto& node : stage.nodes)
                for (const auto& attachment : node.attachments) {
                    const auto* model = std::get_if<Model>(&attachment);
                    if (!model || !m_sources)
                        continue;
                    auto [found, inserted] = m_models.try_emplace(model->asset);
                    if (inserted) {
                        auto bytes = m_sources->read_script_source(
                            "project:/" + prepared_model_path(model->asset.text()));
                        if (bytes) {
                            auto decoded = decode_prepared_model(std::as_bytes(
                                std::span(bytes.value().data(), bytes.value().size())));
                            if (decoded) {
                                found->second.model = std::make_shared<const PreparedModel>(
                                    std::move(decoded).value());
                                found->second.bounds = std::make_shared<
                                    const std::vector<std::optional<PreparedModelBounds>>>(
                                    prepared_model_geometry_bounds(*found->second.model));
                                auto tracks = decode_model_morph_catalog(*found->second.model);
                                if (tracks)
                                    found->second.morph_tracks = std::make_shared<
                                        const std::vector<std::vector<ModelMorphTrack>>>(
                                        std::move(*tracks));
                            }
                        }
                    }
                    ModelClipEvaluator evaluator;
#if NOVELTEA_ENABLE_OZZ_ANIMATION
                    evaluator = default_model_clip_evaluator();
#endif
                    if (!found->second.model || !found->second.morph_tracks)
                        continue;
                    const auto defaults =
                        prepared_model_morph_defaults(*found->second.model, model->occurrence);
                    if (!defaults)
                        continue;
                    auto sampled = sample_model_pose_inputs(snapshot, node, found->second.model,
                                                            found->second.bounds, evaluator,
                                                            found->second.morph_tracks, *defaults);
                    if (sampled)
                        result.emplace(node.occurrence, std::move(sampled).value());
                }
        return result;
    }

    void set_voice_locale(std::optional<std::string> locale) { m_voice_locale = std::move(locale); }

    void set_text_locale(std::string_view locale)
    {
        if (m_text_locale == locale)
            return;
        m_text_locale = std::string(locale);
        set_playback_locale(locale);
        refresh_image_paths();
    }

    [[nodiscard]] DropMaskLookup drop_masks(const StageSnapshot&) const override
    {
        return [this](const AssetId& asset, bool luminance) -> std::optional<DropMaskView> {
            const auto path = m_image_paths.find(asset);
            if (!m_sources || path == m_image_paths.end())
                return std::nullopt;
            // Cache only within this admitted headless run. Both localized aliases
            // and repeated Drops share the same immutable source raster.
            auto [entry, inserted] = m_masks.try_emplace(path->second);
            if (inserted) {
                auto bytes = m_sources->read_script_source(path->second);
                if (bytes && !bytes.value_if()->empty() && bytes.value_if()->size() <= UINT32_MAX) {
                    const auto& source = *bytes.value_if();
                    bx::DefaultAllocator allocator;
                    auto* image = bimg::imageParse(&allocator, source.data(),
                                                   static_cast<std::uint32_t>(source.size()),
                                                   bimg::TextureFormat::RGBA8);
                    if (image) {
                        bimg::ImageMip mip{};
                        if (image->m_numLayers == 1 && bimg::imageGetNumSlices(*image) == 1 &&
                            bimg::imageGetRawData(*image, 0, 0, image->m_data, image->m_size,
                                                  mip) &&
                            mip.m_format == bimg::TextureFormat::RGBA8 && mip.m_width > 0 &&
                            mip.m_height > 0 && mip.m_width <= UINT16_MAX &&
                            mip.m_height <= UINT16_MAX &&
                            std::uint64_t{mip.m_width} * mip.m_height * 4 == mip.m_size) {
                            entry->second = noveltea::assets::decode_region_mask_coverage(
                                std::span<const std::uint8_t>{mip.m_data, mip.m_size},
                                static_cast<std::uint16_t>(mip.m_width),
                                static_cast<std::uint16_t>(mip.m_height), false);
                        }
                        bimg::imageFree(image);
                    }
                }
            }
            if (!entry->second || !entry->second->valid())
                return std::nullopt;
            const auto& mask = *entry->second;
            return DropMaskView{mask.width, mask.height,
                                luminance ? std::span<const std::uint8_t>{mask.luminance}
                                          : std::span<const std::uint8_t>{mask.coverage}};
        };
    }

    [[nodiscard]] Result<void, Diagnostics>
    reconcile_snapshot(const RuntimePresentationSnapshot& snapshot) override
    {
        if (m_project) {
            for (const auto& entry : snapshot.desired_audio) {
                if (auto verified = verify_audio_asset(entry.asset, entry.purpose); !verified)
                    return verified;
            }
        }
        return noveltea::tooling::HeadlessPresentationRuntime::reconcile_snapshot(snapshot);
    }

    [[nodiscard]] Result<noveltea::runtime::PresentationAcceptance, Diagnostics>
    accept(const AudioOperation& operation) override
    {
        if (operation.action == compiled::AudioAction::Play && operation.asset && m_project) {
            if (auto verified = verify_audio_asset(*operation.asset, operation.purpose); !verified)
                return Result<noveltea::runtime::PresentationAcceptance, Diagnostics>::failure(
                    std::move(verified).error());
        }
        return Result<noveltea::runtime::PresentationAcceptance, Diagnostics>::success({true});
    }

private:
    struct ModelGeometry {
        std::shared_ptr<const PreparedModel> model;
        std::shared_ptr<const std::vector<std::optional<PreparedModelBounds>>> bounds;
        std::shared_ptr<const std::vector<std::vector<ModelMorphTrack>>> morph_tracks;
    };
    mutable std::map<AssetId, ModelGeometry> m_models;
    void refresh_image_paths()
    {
        m_image_paths.clear();
        m_masks.clear();
        if (!m_project)
            return;
        for (const auto& asset : m_project->assets()) {
            const auto* resolved = m_project->resolve_asset(asset.id, m_text_locale);
            if (resolved && resolved->kind == compiled::AssetKind::Image) {
                // Compiled asset paths are package-relative, while the source
                // port requires an explicit project namespace.
                m_image_paths.emplace(asset.id, resolved->path.starts_with("project:/")
                                                    ? resolved->path
                                                    : "project:/" + resolved->path);
            }
        }
    }

    [[nodiscard]] Result<void, Diagnostics> verify_audio_asset(const AssetId& asset,
                                                               compiled::AudioPurpose purpose) const
    {
        const auto voice =
            m_voice_locale ? std::optional<std::string_view>{*m_voice_locale} : std::nullopt;
        const auto* resolved = m_project->resolve_audio_asset(asset, purpose, m_text_locale, voice);
        if (!resolved || resolved->kind != compiled::AssetKind::Audio)
            return Result<void, Diagnostics>::failure(
                {{.code = "audio.unresolved_asset",
                  .message =
                      "Audio asset could not be resolved for active locales: " + asset.text()}});
        if (m_verify_audio_sources && m_sources) {
            const auto path = resolved->path.starts_with("project:/")
                                  ? resolved->path
                                  : "project:/" + resolved->path;
            auto bytes = m_sources->read_script_source(path);
            if ((!bytes || bytes.value_if()->empty()) &&
                !m_package_prepared_audio.contains(resolved->path))
                return Result<void, Diagnostics>::failure(
                    {{.code = "audio.missing_asset_source",
                      .message = "Resolved audio asset source is unavailable: " + resolved->path}});
        }
        return Result<void, Diagnostics>::success();
    }

    const CompiledProject* m_project = nullptr;
    std::string m_text_locale;
    std::optional<std::string> m_voice_locale;
    bool m_verify_audio_sources = false;
    const noveltea::runtime::ScriptSourcePort* m_sources = nullptr;
    std::map<AssetId, std::string> m_image_paths;
    std::unordered_set<std::string> m_package_prepared_audio;
    mutable std::map<std::string, std::optional<noveltea::assets::RegionMaskCoverage>> m_masks;
};

std::string read_all(std::istream& stream)
{
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

std::optional<std::string> read_file(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    return read_all(file);
}

std::string runtime_package_entry_path(std::string_view path)
{
    constexpr std::string_view project_prefix = "project:/";
    return path.starts_with(project_prefix) ? std::string(path.substr(project_prefix.size()))
                                            : std::string(path);
}

struct HeadlessRuntimeInput {
    LoadedCompiledPackage package;
    std::string runtime_locale;
};

void strip_shader_material_sources(Json& metadata)
{
    auto* shaders = json_access::member(metadata, "shaders");
    if (!shaders || !shaders->is_object())
        return;
    for (auto& shader_entry : shaders->object_range()) {
        auto& shader = shader_entry.value();
        if (!shader.is_object())
            continue;
        auto* stages = json_access::member(shader, "stages");
        if (!stages || !stages->is_object())
            continue;
        for (auto& stage_entry : stages->object_range()) {
            auto& stage = stage_entry.value();
            if (!stage.is_object())
                continue;
            stage.erase("source");
            stage.erase("source_text");
            stage.erase("editor_preview");
            stage.erase("compile_cache");
        }
    }
}

Result<HeadlessRuntimeInput, Diagnostics> make_headless_running_game_input(
    Json gameplay, std::optional<Json> shader_materials, std::string runtime_locale,
    std::vector<std::string> shader_variants = {}, PreparedMediaCatalog prepared_media = {},
    const std::set<std::string>* export_paths = nullptr)
{
    auto decoded_project = decode_compiled_project(gameplay, "game");
    if (!decoded_project) {
        return Result<HeadlessRuntimeInput, Diagnostics>::failure(
            std::move(decoded_project).error());
    }

    if (runtime_locale.empty())
        runtime_locale = decoded_project.value_if()->localization().default_locale;
    Json entries = Json::array({Json::object({{"path", "game"}, {"size", 0}})});
    std::vector<RuntimePackageFile> files{{"game", 0, std::nullopt}};
    for (const auto& asset : decoded_project.value_if()->assets()) {
        const auto package_path = runtime_package_entry_path(asset.path);
        if (asset.kind == compiled::AssetKind::Video &&
            (!export_paths || !export_paths->contains(package_path)))
            continue;
        entries.push_back(Json::object({{"path", package_path}, {"size", 0}}));
        files.push_back({package_path, 0, std::nullopt});
        if (asset.speech_timing &&
            (!export_paths ||
             export_paths->contains(prepared_speech_path(asset.id.text())))) {
            const auto speech_path = prepared_speech_path(asset.id.text());
            entries.push_back(Json::object({{"path", speech_path}, {"size", 0}}));
            files.push_back({speech_path, 0, std::nullopt});
        }
    }

    for (const auto& locale : decoded_project.value_if()->localization().locales) {
        if (!locale.catalog_path)
            continue;
        const auto path = runtime_package_entry_path(*locale.catalog_path);
        entries.push_back(Json::object({{"path", path}, {"size", 0}}));
        files.push_back({path, 0, std::nullopt});
    }

    std::set<std::string> prepared_media_paths;
    const auto add_prepared_media = [&](const std::string& path) {
        if (!prepared_media_paths.insert(path).second)
            return;
        entries.push_back(Json::object({{"path", path}, {"size", 0}}));
        files.push_back({path, 0, std::nullopt});
    };
    for (const auto& video : prepared_media.videos)
        for (const auto& path : video.file_paths())
            add_prepared_media(path);

    if (export_paths)
        for (const auto& path : *export_paths)
            if (path.starts_with("assets/.prepared-media/"))
                add_prepared_media(path);

    Json manifest = Json::object({
        {"format", "noveltea.runtime-package"},
        {"runtime_api_version", player_runtime_api_version},
        {"kind", "runtime"},
        {"created_by", "noveltea"},
        {"project", Json::object({{"name", decoded_project.value_if()->identity().name},
                                  {"version", decoded_project.value_if()->identity().version}})},
        {"display",
         Json::object(
             {{"reference_resolution",
               Json::object(
                   {{"width",
                     decoded_project.value_if()->settings().display.reference_resolution.width},
                    {"height",
                     decoded_project.value_if()->settings().display.reference_resolution.height}})},
              {"world_raster_policy",
               decoded_project.value_if()->settings().display.world_raster_policy ==
                       compiled::WorldRasterPolicy::Native
                   ? "native"
                   : "capped"},
              {"bar_color", decoded_project.value_if()->settings().display.bar_color}})},
        {"accessibility",
         Json::object(
             {{"ui_scale",
               Json::object(
                   {{"enabled",
                     decoded_project.value_if()->settings().accessibility.ui_scale.enabled},
                    {"minimum",
                     decoded_project.value_if()->settings().accessibility.ui_scale.minimum},
                    {"maximum",
                     decoded_project.value_if()->settings().accessibility.ui_scale.maximum}})},
              {"text_scale",
               Json::object(
                   {{"enabled",
                     decoded_project.value_if()->settings().accessibility.text_scale.enabled},
                    {"minimum",
                     decoded_project.value_if()->settings().accessibility.text_scale.minimum},
                    {"maximum",
                     decoded_project.value_if()->settings().accessibility.text_scale.maximum}})}})},
        {"shader_variants", Json::array()},
        {"entries", entries},
    });

    if (shader_materials) {
        auto decoded_materials =
            decode_shader_material_manifest(*shader_materials, "shader-materials.json");
        if (!decoded_materials) {
            return Result<HeadlessRuntimeInput, Diagnostics>::failure(
                std::move(decoded_materials).error());
        }
        if (shader_variants.empty()) {
            std::set<std::string> inferred;
            for (const auto& shader : decoded_materials.value_if()->shaders)
                for (const auto& stage : shader.stages)
                    for (const auto& binary : stage.compiled)
                        if (!binary.path.starts_with("system:/"))
                            inferred.insert(binary.variant);
            if (inferred.empty())
                for (const auto& shader : decoded_materials.value_if()->shaders)
                    for (const auto& stage : shader.stages)
                        for (const auto& binary : stage.compiled)
                            inferred.insert(binary.variant);
            shader_variants.assign(inferred.begin(), inferred.end());
        }
        std::set<std::string> binary_paths;
        bool has_shader_sources = false;
        for (const auto& shader : decoded_materials.value_if()->shaders) {
            for (const auto& stage : shader.stages) {
                has_shader_sources =
                    has_shader_sources || !stage.source.empty() || !stage.source_text.empty();
                for (const auto& binary : stage.compiled) {
                    if (binary.path.starts_with("system:/"))
                        continue;
                    const auto package_path = runtime_package_entry_path(binary.path);
                    if (binary_paths.insert(package_path).second) {
                        entries.push_back(Json::object({{"path", package_path}, {"size", 0}}));
                        files.push_back({package_path, 0, std::nullopt});
                    }
                }
            }
        }
        entries.push_back(Json::object({{"path", "shader-materials.json"}, {"size", 0}}));
        files.push_back({"shader-materials.json", 0, std::nullopt});
        manifest["entries"] = std::move(entries);
        manifest["shader_variants"] = std::move(shader_variants);
        if (has_shader_sources)
            manifest["kind"] = "editable";
        manifest["shader_materials"] = Json::object({{"entry", "shader-materials.json"},
                                                     {"schema", "noveltea.shader-materials"},
                                                     {"sources_stripped", !has_shader_sources}});
    }

    auto typed_manifest = decode_runtime_package_manifest(manifest, "manifest.json");
    if (!typed_manifest)
        return Result<HeadlessRuntimeInput, Diagnostics>::failure(
            std::move(typed_manifest).error());
    std::optional<noveltea::ShaderMaterialProject> typed_shader_materials;
    if (shader_materials) {
        auto decoded = decode_shader_material_manifest(*shader_materials, "shader-materials.json");
        if (!decoded)
            return Result<HeadlessRuntimeInput, Diagnostics>::failure(std::move(decoded).error());
        typed_shader_materials = std::move(*decoded.value_if());
    }
    auto package = assemble_compiled_package(
        std::move(*decoded_project.value_if()), std::move(*typed_manifest.value_if()),
        std::move(typed_shader_materials), std::move(files), std::move(prepared_media));
    if (!package)
        return Result<HeadlessRuntimeInput, Diagnostics>::failure(std::move(package).error());
    return Result<HeadlessRuntimeInput, Diagnostics>::success(HeadlessRuntimeInput{
        .package = std::move(*package.value_if()), .runtime_locale = std::move(runtime_locale)});
}

[[nodiscard]] bool contained_by_root(const std::filesystem::path& root,
                                     const std::filesystem::path& path)
{
    std::error_code error;
    const auto real_root = std::filesystem::weakly_canonical(root, error);
    if (error)
        return false;
    const auto real_path = std::filesystem::weakly_canonical(path, error);
    if (error)
        return false;
    const auto relative = std::filesystem::relative(real_path, real_root, error);
    if (error || relative.empty() || relative.is_absolute())
        return false;
    return std::none_of(relative.begin(), relative.end(),
                        [](const auto& part) { return part == ".."; });
}

[[nodiscard]] bool safe_project_relative_path(std::string_view value)
{
    if (value.empty() || value.front() == '/' || value.front() == '\\' ||
        value.find('\\') != std::string_view::npos || value.find(':') != std::string_view::npos ||
        value.find("//") != std::string_view::npos) {
        return false;
    }
    std::size_t start = 0;
    while (start <= value.size()) {
        const auto slash = value.find('/', start);
        const auto part = value.substr(
            start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
        if (part.empty() || part == "." || part == "..")
            return false;
        if (slash == std::string_view::npos)
            break;
        start = slash + 1;
    }
    return true;
}

class ToolingScriptSource final : public noveltea::runtime::ScriptSourcePort {
public:
    void add(std::string logical_path, std::string source)
    {
        m_sources.insert_or_assign(std::move(logical_path), std::move(source));
    }

    [[nodiscard]] bool mount_project_root(const std::filesystem::path& root,
                                          bool immutable_resources = false)
    {
        std::error_code error;
        const auto canonical = std::filesystem::weakly_canonical(root, error);
        if (error || canonical.empty() || !std::filesystem::is_directory(canonical, error) || error)
            return false;
        m_project_root = canonical;
        m_immutable_resources = immutable_resources;
        return true;
    }

    [[nodiscard]] Result<std::string, noveltea::runtime::ScriptSourceError>
    read_script_source(std::string_view logical_path) const override
    {
        const auto found = m_sources.find(std::string(logical_path));
        if (found != m_sources.end())
            return Result<std::string, noveltea::runtime::ScriptSourceError>::success(
                found->second);

        if (!m_immutable_resources && logical_path.starts_with("project:/assets/.prepared-models/"))
            return Result<std::string, noveltea::runtime::ScriptSourceError>::failure(
                {"Pinned Prepared Model source is unavailable: " + std::string(logical_path)});

        constexpr std::string_view project_prefix = "project:/";
        if (m_project_root && logical_path.starts_with(project_prefix)) {
            const auto relative = logical_path.substr(project_prefix.size());
            if (safe_project_relative_path(relative)) {
                const auto candidate = *m_project_root / filesystem_path_from_utf8(relative);
                if (contained_by_root(*m_project_root, candidate)) {
                    if (const auto source = read_file(candidate))
                        return Result<std::string, noveltea::runtime::ScriptSourceError>::success(
                            *source);
                }
            }
        }
        return Result<std::string, noveltea::runtime::ScriptSourceError>::failure(
            {"Script source not found: " + std::string(logical_path)});
    }

    [[nodiscard]] Result<PersistableValue, std::string>
    read_data_asset(std::string_view logical_path) const override
    {
        auto source = read_script_source(logical_path);
        if (!source)
            return Result<PersistableValue, std::string>::failure(source.error().message);
        return decode_data_asset(source.value());
    }

private:
    std::unordered_map<std::string, std::string> m_sources;
    std::optional<std::filesystem::path> m_project_root;
    bool m_immutable_resources = false;
};

Result<std::unique_ptr<noveltea::runtime::RunningGame>, Diagnostics>
load_headless_running_game(HeadlessRuntimeInput input, noveltea::script::ScriptRuntime& scripts,
                           HeadlessProjectPresentation& presentation, TypedSaveSlotStore& saves,
                           const noveltea::runtime::ScriptSourcePort& sources,
                           noveltea::runtime::RuntimeProfileContext profile = {},
                           noveltea::runtime::RuntimeBudgetConfiguration budget = {},
                           std::optional<std::string> voice_locale = std::nullopt,
                           bool verify_audio_sources = false)
{
    static noveltea::presentation::RuntimePresentationModel presentation_model;
    presentation.bind_drop_sources(input.package.project(), input.runtime_locale, sources,
                                   std::move(voice_locale), verify_audio_sources);
    auto game = noveltea::runtime::RunningGame::create(
        std::move(input.package), scripts, scripts, presentation_model, presentation, saves,
        std::move(input.runtime_locale), PersistableValue{PersistableValue::Object{}},
        std::move(profile), budget);
    if (game) {
        presentation.rebind_package((*game.value_if())->package());
        presentation.set_text_locale((*game.value_if())->runtime_locale());
    }
    return game;
}

const char* export_severity_to_string(PackageExportSeverity severity)
{
    switch (severity) {
    case PackageExportSeverity::Info:
        return "info";
    case PackageExportSeverity::Warning:
        return "warning";
    case PackageExportSeverity::Error:
        return "error";
    }
    return "error";
}

Json export_diagnostics_to_json(const std::vector<PackageExportDiagnostic>& diagnostics)
{
    Json result = Json::array();
    for (const auto& diagnostic : diagnostics) {
        result.push_back(Json::object({{"severity", export_severity_to_string(diagnostic.severity)},
                                       {"category", diagnostic.category},
                                       {"path", diagnostic.path},
                                       {"message", diagnostic.message}}));
    }
    return result;
}

Json shader_compile_diagnostics_to_json(
    const std::vector<noveltea::ShaderCompileDiagnostic>& diagnostics)
{
    Json result = Json::array();
    for (const auto& diagnostic : diagnostics) {
        result.push_back(
            Json::object({{"severity", std::string(noveltea::to_string(diagnostic.severity))},
                          {"code", std::string(noveltea::to_string(diagnostic.code))},
                          {"shader", diagnostic.shader.string()},
                          {"stage", std::string(noveltea::to_string(diagnostic.stage))},
                          {"variant", diagnostic.variant},
                          {"sourcePath", filesystem_path_to_utf8(diagnostic.source_path)},
                          {"outputPath", filesystem_path_to_utf8(diagnostic.output_path)},
                          {"commandLine", diagnostic.command_line},
                          {"exitCode", diagnostic.exit_code},
                          {"message", diagnostic.message}}));
        if (diagnostic.line)
            result.at(result.size() - 1)["line"] = *diagnostic.line;
    }
    return result;
}

Json reflected_inputs_to_json(const std::vector<noveltea::ShaderReflectedInput>& inputs)
{
    Json result = Json::array();
    for (const auto& input : inputs) {
        result.push_back(Json::object({
            {"name", input.name},
            {"kind", input.kind == noveltea::ShaderReflectedInputKind::SampledImage
                         ? "sampled-image"
                         : "uniform"},
            {"type", input.type},
            {"arraySize", input.array_size},
            {"registerIndex", input.register_index},
            {"registerCount", input.register_count},
        }));
    }
    return result;
}

Json source_program_outputs_to_json(
    std::string_view program, const noveltea::ShaderSourceProgramCompileResult& compile_result)
{
    Json result = Json::array();
    for (const auto& output : compile_result.outputs) {
        Json dependency_revisions = Json::array();
        for (const auto& dependency : output.dependency_revisions)
            dependency_revisions.push_back(Json::object(
                {{"identity", dependency.identity}, {"contentHash", dependency.content_hash}}));
        Json item = Json::object({
            {"program", program},
            {"programIdentity", compile_result.program_identity},
            {"stage", std::string(noveltea::to_string(output.stage))},
            {"variant", output.variant},
            {"sourceIdentity", output.source_identity},
            {"dependencies", output.dependencies},
            {"dependencyRevisions", std::move(dependency_revisions)},
            {"outputPath", filesystem_path_to_utf8(output.output_path)},
            {"runtimePath", output.runtime_path},
            {"cacheKey", output.cache_key},
            {"byteHash", output.byte_hash},
            {"byteSize", output.byte_size},
            {"reflectedInputs", reflected_inputs_to_json(output.reflected_inputs)},
            {"cacheHit", output.cache_hit},
        });
        if (output.browser_payload)
            item["browserPayload"] = *output.browser_payload;
        result.push_back(std::move(item));
    }
    return result;
}

Json ok(Json payload = Json::object())
{
    payload["ok"] = true;
    return payload;
}

Json fail(std::string message, Json diagnostics = Json::array())
{
    return Json::object(
        {{"ok", false}, {"error", std::move(message)}, {"diagnostics", std::move(diagnostics)}});
}

Json compiled_project_admission_failure(std::string message, Json diagnostics = Json::array())
{
    auto result = fail(std::move(message), std::move(diagnostics));
    result["compiledProjectAdmissionRejected"] = true;
    return result;
}

Json compiled_diagnostics_to_json(const Diagnostics& diagnostics)
{
    Json result = Json::array();
    for (const auto& diagnostic : diagnostics) {
        const char* severity = "error";
        switch (diagnostic.severity) {
        case ErrorSeverity::Info:
            severity = "info";
            break;
        case ErrorSeverity::Warning:
            severity = "warning";
            break;
        case ErrorSeverity::Error:
            severity = "error";
            break;
        case ErrorSeverity::Fatal:
            severity = "error";
            break;
        }
        result.push_back(Json::object({{"severity", severity},
                                       {"code", diagnostic.code},
                                       {"category", diagnostic.code},
                                       {"path", diagnostic.source_path},
                                       {"message", diagnostic.message}}));
    }
    return result;
}

Result<void, Diagnostics> certify_compiled_export(const Json& project,
                                                  const PackageExportOptions& options)
{
    ToolingScriptSource source;
    Diagnostics diagnostics;
    for (const auto& entry : options.file_entries) {
        auto content = read_file(entry.source);
        if (!content) {
            diagnostics.push_back({.code = "export.asset_read_failed",
                                   .message = "Could not read export asset '" +
                                              filesystem_path_to_utf8(entry.source) + "'.",
                                   .severity = ErrorSeverity::Error,
                                   .source_path = entry.package_path});
            continue;
        }
        source.add("project:/" + entry.package_path, *content);
    }
    for (const auto& entry : options.text_entries)
        source.add("project:/" + entry.package_path, entry.text);
    if (!diagnostics.empty())
        return Result<void, Diagnostics>::failure(std::move(diagnostics));

    noveltea::script::ScriptRuntime scripts;
    auto initialized = scripts.initialize({&source});
    if (!initialized) {
        diagnostics.push_back({.code = "runtime.lua_initialization_failed",
                               .message = initialized.error().message,
                               .severity = ErrorSeverity::Error,
                               .source_path = initialized.error().chunk});
        return Result<void, Diagnostics>::failure(std::move(diagnostics));
    }
    TypedMemorySaveSlotStore saves;
    HeadlessProjectPresentation presentation;
    auto shader_material_metadata = options.shader_material_metadata;
    if (shader_material_metadata && options.strip_shader_sources)
        strip_shader_material_sources(*shader_material_metadata);
    PreparedMediaCatalog prepared_media;
    for (const auto& entry : options.text_entries) {
        if (entry.package_path != "assets/.prepared-media/manifest.json")
            continue;
        auto decoded = decode_prepared_media_catalog_json(entry.text, entry.package_path);
        if (!decoded)
            return Result<void, Diagnostics>::failure(std::move(decoded).error());
        prepared_media = std::move(decoded).value();
    }
    std::set<std::string> export_paths;
    for (const auto& entry : options.file_entries)
        export_paths.insert(entry.package_path);
    for (const auto& entry : options.text_entries)
        export_paths.insert(entry.package_path);
    for (const auto& video : prepared_media.videos) {
        for (const auto& path : video.file_paths())
            if (!export_paths.contains(path))
                return Result<void, Diagnostics>::failure(
                    {{.code = "export.missing_prepared_media",
                      .message = "Prepared video file is absent from export inventory.",
                      .source_path = path}});
    }
    auto input = make_headless_running_game_input(project, std::move(shader_material_metadata), {},
                                                  options.shader_variants,
                                                  std::move(prepared_media), &export_paths);
    if (!input)
        return Result<void, Diagnostics>::failure(std::move(input).error());
    auto runtime = load_headless_running_game(std::move(*input.value_if()), scripts, presentation,
                                              saves, source);
    if (!runtime)
        return Result<void, Diagnostics>::failure(std::move(runtime).error());
    return Result<void, Diagnostics>::success();
}

std::optional<Json> compiled_project_from_request(const Json& request, Json& error_response,
                                                  std::set<std::string>* features = nullptr)
{
    const auto* project_it = json_access::member(request, "project");
    if (!project_it) {
        error_response = compiled_project_admission_failure("Request requires compiled project.");
        return std::nullopt;
    }
    Json project = *project_it;
    if (project.is_string()) {
        auto parsed = json_access::parse(project.as_string_view());
        if (!parsed) {
            error_response =
                compiled_project_admission_failure("Compiled project JSON is malformed.");
            return std::nullopt;
        }
        project = std::move(*parsed);
    }
    auto decoded = decode_compiled_project(project, "game");
    if (!decoded) {
        error_response = compiled_project_admission_failure(
            "Compiled project validation failed.", compiled_diagnostics_to_json(decoded.error()));
        return std::nullopt;
    }
    if (features)
        *features = decoded.value().required_features();
    return project;
}

bool diagnostics_have_errors(const Diagnostics& diagnostics)
{
    return std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.severity == ErrorSeverity::Error ||
               diagnostic.severity == ErrorSeverity::Fatal;
    });
}

Json run_compiled_playback(const Json& request, bool immutable_resources = false,
                           const std::function<bool()>& cancelled = {})
{
    const auto stopped = [&] { return cancelled && cancelled(); };
    if (stopped())
        return fail("Runtime Test cancelled.");
    Json error_response;
    auto project = compiled_project_from_request(request, error_response);
    if (!project)
        return error_response;
    const auto* spec_it = json_access::member(request, "spec");
    if (!spec_it)
        return fail("Request requires a playback spec.");
    auto decoded_spec = editor::decode_editor_playback_text(json_access::dump(*spec_it));
    if (!decoded_spec)
        return fail("Playback spec parse failed.",
                    compiled_diagnostics_to_json(decoded_spec.error()));
    const auto* typed_spec = decoded_spec.value_if();
    const bool needs_rollback = typed_spec->requires_rollback_capture();

    ToolingScriptSource sources;
    if (const auto* provided = json_access::member(request, "projectTextSources"); provided) {
        if (!provided->is_object())
            return fail("Runtime Test projectTextSources must be an object.");
        for (const auto& [relative, source] : provided->object_range()) {
            if (!safe_project_relative_path(relative) || !source.is_string())
                return fail("Runtime Test projectTextSources contains an invalid entry.");
            sources.add("project:/" + relative, source.as<std::string>());
        }
    }
    bool has_project_root = false;
    std::filesystem::path project_root;
    if (const auto* root = json_access::member(request, "projectRoot"); root && !root->is_null()) {
        if (!root->is_string())
            return fail("Runtime Test projectRoot must be a string or null.");
        const auto candidate =
            filesystem_path_from_utf8(json_access::get_or<std::string>(*root, {}));
        if (!sources.mount_project_root(candidate, immutable_resources))
            return fail("Runtime Test project root is unavailable.");
        std::error_code error;
        project_root = std::filesystem::canonical(candidate, error);
        if (error)
            return fail("Runtime Test project root is unavailable.");
        has_project_root = true;
    }
    if (const auto* entries = json_access::member(request, "preparedModelEntries"); entries) {
        if (!has_project_root || !entries->is_array())
            return fail("Prepared Model entries require a pinned Project root.");
        std::set<std::string> paths;
        const auto cache = project_root / ".noveltea/build/prepared-models";
        for (const auto& directory :
             {project_root / ".noveltea", project_root / ".noveltea/build", cache})
            if (std::filesystem::is_symlink(std::filesystem::symlink_status(directory)))
                return fail("Prepared Model cache traverses a symlink.");
        for (const auto& entry : entries->array_range()) {
            const auto path = json_access::value_or(entry, "packagePath", std::string{});
            const auto hash = json_access::value_or(entry, "expectedSha256", std::string{});
            const auto source =
                filesystem_path_from_utf8(json_access::value_or(entry, "source", std::string{}));
            constexpr std::string_view prefix = "assets/.prepared-models/";
            constexpr std::string_view suffix = "/model.ntpm";
            if (!path.starts_with(prefix) || !path.ends_with(suffix) ||
                path.size() <= prefix.size() + suffix.size())
                return fail("Invalid pinned Prepared Model entry.");
            const auto asset = AssetId::create(
                path.substr(prefix.size(), path.size() - prefix.size() - suffix.size()));
            if (!asset || path != prepared_model_path(asset.value().text()) ||
                !paths.insert(path).second || hash.size() != 71 || !hash.starts_with("sha256:") ||
                source.parent_path() != cache || source.filename() != hash.substr(7) ||
                std::filesystem::is_symlink(std::filesystem::symlink_status(source)))
                return fail("Invalid pinned Prepared Model entry.");
            std::error_code error;
            const auto size = std::filesystem::file_size(source, error);
            if (error || size > prepared_model_max_artifact_bytes)
                return fail("Prepared Model artifact unavailable or oversized.");
            const auto bytes = read_file(source);
            if (!bytes ||
                "sha256:" + sha256_hex(std::as_bytes(std::span(bytes->data(), bytes->size()))) !=
                    hash)
                return fail("Prepared Model artifact changed after admission.");
            sources.add("project:/" + path, *bytes);
        }
    }
    std::unordered_set<std::string> prepared_audio_paths;
    if (const auto* entries = json_access::member(request, "preparedAudioPaths"); entries) {
        if (!entries->is_array())
            return fail("Prepared Audio paths must be an array.");
        for (const auto& entry : entries->array_range()) {
            if (!entry.is_string())
                return fail("Prepared Audio path must be a string.");
            const auto path = entry.as<std::string>();
            if (path.starts_with("assets/.prepared-audio/") && safe_project_relative_path(path))
                prepared_audio_paths.insert(path);
        }
    }

    noveltea::script::ScriptRuntime scripts;
    auto initialized = scripts.initialize({&sources});
    if (!initialized)
        return fail("Lua runtime initialization failed.");
    auto presentation = std::make_unique<HeadlessProjectPresentation>();
    std::optional<Json> shader_material_metadata;
    if (const auto* metadata = json_access::member(request, "shaderMaterialMetadata"); metadata) {
        if (!metadata->is_null() && !metadata->is_object())
            return fail("Runtime Test shaderMaterialMetadata must be an object or null.");
        if (!metadata->is_null())
            shader_material_metadata = *metadata;
    }
    std::vector<std::string> shader_variants;
    if (const auto* variants = json_access::member(request, "shaderVariants"); variants) {
        if (!variants->is_array())
            return fail("Runtime Test shaderVariants must be an array.");
        for (const auto& variant : variants->array_range()) {
            if (!variant.is_string() || variant.as_string_view().empty())
                return fail("Runtime Test shaderVariants contains an invalid entry.");
            shader_variants.push_back(variant.as<std::string>());
        }
    }
    PreparedMediaCatalog prepared_media;
    if (const auto* manifest = json_access::member(request, "preparedMediaManifest"); manifest) {
        if (!manifest->is_string())
            return compiled_project_admission_failure(
                "Runtime Test preparedMediaManifest must be a string.");
        auto decoded = decode_prepared_media_catalog_json(manifest->as_string_view(),
                                                          "assets/.prepared-media/manifest.json");
        if (!decoded)
            return compiled_project_admission_failure(
                "Invalid prepared media for Runtime Test.",
                compiled_diagnostics_to_json(decoded.error()));
        prepared_media = std::move(*decoded.value_if());
    }
    const auto locale = immutable_resources
                            ? project->at("localization").at("defaultLocale").as<std::string>()
                            : std::string("en");
    auto input =
        make_headless_running_game_input(*project, std::move(shader_material_metadata), locale,
                                         std::move(shader_variants), std::move(prepared_media));
    if (!input)
        return compiled_project_admission_failure("Compiled runtime load failed.",
                                                  compiled_diagnostics_to_json(input.error()));
    MemoryPlayerProfileStorage profile_storage;
    Diagnostics profile_recovery;
    const auto& compiled = input.value_if()->package.project();
    auto opened_profile = PlayerProfileRepository::open(
        profile_storage, compiled.profile_declarations(), compiled.settings().accessibility,
        profile_recovery, compiled.localization().default_locale, compiled.input_actions());
    if (!opened_profile)
        return compiled_project_admission_failure(
            "Test profile initialization failed.",
            compiled_diagnostics_to_json(opened_profile.error()));
    auto profile = std::move(*opened_profile.value_if());
    auto& saves = profile.save_slots();
    const auto apply_voice_locale =
        [&](const CompiledProject& project,
            const editor::TypedPlaybackVoiceLocaleInput& change) -> Diagnostics {
        if (change.locale && !project.localization().supports_voice_locale(*change.locale))
            return {{.code = "settings.unknown_voice_locale",
                     .message = "Voice locale is not declared by the compiled Project."}};
        auto settings = profile.settings().with_preference(RuntimeVoiceLocaleChange{change.locale});
        if (!settings)
            return std::move(settings).error();
        auto saved = profile.save_settings(*settings.value_if());
        if (!saved)
            return std::move(saved).error();
        presentation->set_voice_locale(change.locale);
        return {};
    };

    std::vector<editor::TypedPlaybackStepReport> steps;
    std::vector<editor::TypedPlaybackExpectationReport> final_expectations;
    std::vector<noveltea::runtime::RuntimeEvent> all_events;
    Diagnostics all_diagnostics;
    bool passed = true;
    // Leading profile/settings steps precede creation, so On Game Ready and the
    // startup branch see exactly the seeded profile. Preserve each step's snapshot
    // for its own assertions, rather than observing later seeds retroactively.
    std::vector<PlayerProfileState> prestart_profiles;
    for (const auto& step : typed_spec->steps) {
        if (stopped())
            return fail("Runtime Test cancelled.");
        const auto* seed = std::get_if<ProfileStateSeed>(&step.input);
        const auto* voice = std::get_if<editor::TypedPlaybackVoiceLocaleInput>(&step.input);
        if (!seed && !voice)
            break;
        editor::TypedPlaybackStepReport report;
        report.index = step.index;
        if (seed) {
            auto prepared =
                noveltea::runtime::prepare_profile_seed(compiled, profile.state(), *seed);
            if (!prepared)
                report.diagnostics = std::move(prepared).error();
            else {
                auto published =
                    profile.publish_state(profile.generation(), std::move(prepared).value());
                report.diagnostics = std::move(published.diagnostics);
                if (!published.accepted)
                    report.diagnostics.push_back({.code = "profile.seed_rejected",
                                                  .message = "Profile seed was not admitted."});
            }
        } else
            report.diagnostics = apply_voice_locale(compiled, *voice);
        report.handled = !diagnostics_have_errors(report.diagnostics);
        passed &= report.handled;
        append_diagnostics(all_diagnostics, report.diagnostics);
        steps.push_back(std::move(report));
        prestart_profiles.push_back(profile.state());
    }
    std::unique_ptr<noveltea::script::ScriptRuntime> replacement_scripts;
    presentation->set_prepared_audio_paths(prepared_audio_paths);
    auto runtime = load_headless_running_game(
        std::move(*input.value_if()), scripts, *presentation, saves, sources,
        {.repository = &profile}, {.capture_rollback = needs_rollback},
        profile.settings().preferences().voice_locale, has_project_root);
    if (!runtime)
        return compiled_project_admission_failure("Compiled runtime load failed.",
                                                  compiled_diagnostics_to_json(runtime.error()));

    auto& running_game = **runtime.value_if();
    const auto session = [&]() -> noveltea::runtime::RuntimeSession& {
        return running_game.session();
    };
    const auto settle_headless_presentation =
        [&](noveltea::runtime::RuntimeDispatchResult& result) {
            while (auto completion = presentation->take_completion(session())) {
                auto completed = session().dispatch(std::move(*completion));
                result.events.insert(result.events.end(),
                                     std::make_move_iterator(completed.events.begin()),
                                     std::make_move_iterator(completed.events.end()));
                result.diagnostics.insert(result.diagnostics.end(),
                                          std::make_move_iterator(completed.diagnostics.begin()),
                                          std::make_move_iterator(completed.diagnostics.end()));
                if (completed.publication)
                    result.publication = std::move(completed.publication);
                if (completed.disposition == noveltea::runtime::RuntimeInputDisposition::Failed)
                    result.disposition = noveltea::runtime::RuntimeInputDisposition::Failed;
            }
        };
    if (!prestart_profiles.empty()) {
        auto initial = session().publish_initial_state();
        if (!initial.publication || diagnostics_have_errors(initial.diagnostics))
            return compiled_project_admission_failure(
                "Pre-start publication failed.", compiled_diagnostics_to_json(initial.diagnostics));
        for (std::size_t i = 0; i < prestart_profiles.size(); ++i) {
            auto& report = steps[i];
            for (const auto& expectation : typed_spec->steps[i].expectations) {
                auto profile_report = editor::evaluate_profile_playback_expectation(
                    expectation, session().compiled_project(), prestart_profiles[i]);
                auto evaluated = profile_report ? std::move(*profile_report)
                                                : editor::evaluate_playback_expectation(
                                                      expectation, session(), *initial.publication,
                                                      report.events, report.diagnostics);
                passed &= evaluated.passed;
                report.expectations.push_back(std::move(evaluated));
            }
        }
    }
    auto startup = session().dispatch(RuntimeInputMessage{StartRuntimeInput{}});
    settle_headless_presentation(startup);
    std::optional<noveltea::runtime::RuntimePublication> final_publication;
    if (startup.publication)
        final_publication = std::move(startup.publication);
    all_events.insert(all_events.end(), startup.events.begin(), startup.events.end());
    all_diagnostics.insert(all_diagnostics.end(), startup.diagnostics.begin(),
                           startup.diagnostics.end());
    if (startup.disposition == noveltea::runtime::RuntimeInputDisposition::Failed ||
        diagnostics_have_errors(startup.diagnostics))
        passed = false;

    for (std::size_t step_number = prestart_profiles.size(); step_number < typed_spec->steps.size();
         ++step_number) {
        if (stopped())
            return fail("Runtime Test cancelled.");
        const auto& step = typed_spec->steps[step_number];
        if (std::holds_alternative<editor::TypedPlaybackUiClickInput>(step.input))
            return fail("UI click playback input requires run-ui-test.");
        editor::TypedPlaybackStepReport report;
        report.index = step.index;
        const auto* semantic = std::get_if<RuntimeInputMessage>(&step.input);
        auto input = semantic ? *semantic : RuntimeInputMessage{AdvanceTimeInput{}};
        // The modal entry cursor is a real outer transaction boundary. A mock
        // must not settle the blocker in the same transaction that enters it.
        if (input.holds<MockStageActivityOutcomeInput>()) {
            auto entered = session().dispatch(RuntimeInputMessage{AdvanceTimeInput{}});
            settle_headless_presentation(entered);
            if (entered.publication)
                final_publication = std::move(entered.publication);
            if (entered.disposition == noveltea::runtime::RuntimeInputDisposition::Failed ||
                diagnostics_have_errors(entered.diagnostics))
                passed = false;
            all_events.insert(all_events.end(), entered.events.begin(), entered.events.end());
            all_diagnostics.insert(all_diagnostics.end(), entered.diagnostics.begin(),
                                   entered.diagnostics.end());
        }
        if (step.verify_clickable || json_access::value_or(request, "verifySpatial", false))
            report.pre_action_spatial = editor::verify_playback_action(input, session());
        const bool unreachable =
            report.pre_action_spatial &&
            report.pre_action_spatial->verdict == SpatialClickabilityVerdict::ProvenUnreachable;
        noveltea::runtime::RuntimeDispatchResult result;
        bool skip_settle = false;
        std::size_t requested_steps = 0;
        if (const auto* back = input.get_if<RollbackInput>())
            requested_steps = back->steps;
        else if (const auto* forward = input.get_if<RollforwardInput>())
            requested_steps = forward->steps;
        const auto reject = [&](std::string code, std::string message) {
            result.disposition = noveltea::runtime::RuntimeInputDisposition::Failed;
            result.diagnostics.push_back({.code = std::move(code), .message = std::move(message)});
            skip_settle = true;
        };
        if (const auto* seed = std::get_if<ProfileStateSeed>(&step.input)) {
            result.diagnostics = session().seed_profile_state(*seed);
            result.disposition = diagnostics_have_errors(result.diagnostics)
                                     ? noveltea::runtime::RuntimeInputDisposition::Failed
                                     : noveltea::runtime::RuntimeInputDisposition::Handled;
            skip_settle = true;
        } else if (const auto* voice =
                       std::get_if<editor::TypedPlaybackVoiceLocaleInput>(&step.input)) {
            result.diagnostics = apply_voice_locale(session().compiled_project(), *voice);
            result.disposition = diagnostics_have_errors(result.diagnostics)
                                     ? noveltea::runtime::RuntimeInputDisposition::Failed
                                     : noveltea::runtime::RuntimeInputDisposition::Handled;
            skip_settle = true;
        } else if (const auto* locale =
                       std::get_if<editor::TypedPlaybackTextLocaleInput>(&step.input)) {
            // The publication gate must resolve resources in the candidate locale,
            // not the previous locale. Restore the port when the commit is rejected.
            presentation->set_text_locale(locale->locale);
            result = running_game.commit_locale(locale->locale);
            skip_settle = result.disposition == noveltea::runtime::RuntimeInputDisposition::Failed;
            presentation->set_text_locale(session().runtime_locale());
            if (!skip_settle) {
                auto cues = running_game.reconcile_committed_locale_cues();
                append_diagnostics(result.diagnostics, std::move(cues.diagnostics));
                result.events.insert(result.events.end(),
                                     std::make_move_iterator(cues.events.begin()),
                                     std::make_move_iterator(cues.events.end()));
                if (cues.publication)
                    result.publication = std::move(cues.publication);
                if (cues.disposition == noveltea::runtime::RuntimeInputDisposition::Failed)
                    result.disposition = cues.disposition;
            }
        } else if (unreachable)
            passed = false;
        else if (requested_steps != 0) {
            report.steps_applied = 0;
            const bool forward = input.holds<RollforwardInput>();
            const auto available = session().rollback_depth(forward);
            if (step.rollback_clamp)
                requested_steps = std::min(requested_steps, available);
            if (step.rollback_clamp && requested_steps == 0) {
                result.disposition = noveltea::runtime::RuntimeInputDisposition::Handled;
                skip_settle = true;
            } else if (requested_steps > available) {
                reject("rollback.target_unavailable", "Requested rollback history is unavailable.");
            } else {
                input = forward ? RuntimeInputMessage{RollforwardInput{requested_steps}}
                                : RuntimeInputMessage{RollbackInput{requested_steps}};
                result.session_replacement_request = input;
            }
        } else if (const auto* load = input.get_if<LoadRuntimeInput>();
                   load && load->slot.is_quicksave()) {
            const auto present = saves.has_slot(load->slot);
            if (!present) {
                result.disposition = noveltea::runtime::RuntimeInputDisposition::Failed;
                result.diagnostics = present.error();
                skip_settle = true;
            } else if (!present.value())
                reject("checkpoint.quicksave_empty", "No quicksave checkpoint is available.");
            else
                result.session_replacement_request = input;
        } else
            result = session().dispatch(input);
        if (result.session_replacement_request && result.diagnostics.empty()) {
            const auto* load = result.session_replacement_request->get_if<LoadRuntimeInput>();
            const bool rollback = result.session_replacement_request->holds<RollbackInput>() ||
                                  result.session_replacement_request->holds<RollforwardInput>() ||
                                  result.session_replacement_request->holds<TextLogJumpInput>();
            if (!load && !rollback)
                return fail("Unsupported semantic playback session replacement.");
            auto candidate_scripts = std::make_unique<noveltea::script::ScriptRuntime>();
            if (!candidate_scripts->initialize({&sources}))
                return fail("Load candidate Lua initialization failed.");
            candidate_scripts->synchronize_project_data_assets(running_game.package().project());
            candidate_scripts->set_startup_context(running_game.startup_context());
            if (!candidate_scripts->prepare_project_modules(running_game.package().project()) ||
                !candidate_scripts->run_project_bootstrap() ||
                !candidate_scripts->freeze_project_hooks())
                return fail("Load candidate script preparation failed.");
            auto candidate_presentation = std::make_unique<HeadlessProjectPresentation>();
            candidate_presentation->bind_drop_sources(
                running_game.package().project(), running_game.runtime_locale(), sources,
                profile.settings().preferences().voice_locale, has_project_root);
            candidate_presentation->set_prepared_audio_paths(prepared_audio_paths);
            candidate_presentation->rebind_package(running_game.package());
            auto candidate =
                load ? running_game.prepare_load_candidate(load->slot, *candidate_scripts,
                                                           *candidate_presentation)
                     : running_game.prepare_rollback_candidate(*result.session_replacement_request,
                                                               *candidate_scripts,
                                                               *candidate_presentation);
            if (!candidate) {
                result.disposition = noveltea::runtime::RuntimeInputDisposition::Failed;
                result.diagnostics = std::move(candidate).error();
                skip_settle = true;
            } else {
                auto prepared = std::move(*candidate.value_if());
                result = prepared->take_initial_result();
                if (diagnostics_have_errors(result.diagnostics) ||
                    result.disposition == noveltea::runtime::RuntimeInputDisposition::Failed) {
                    result.disposition = noveltea::runtime::RuntimeInputDisposition::Failed;
                    result.publication.reset();
                    skip_settle = true;
                } else {
                    auto previous = running_game.commit_candidate(std::move(prepared));
                    previous.reset();
                    replacement_scripts = std::move(candidate_scripts);
                    presentation = std::move(candidate_presentation);
                    if (report.steps_applied)
                        report.steps_applied = requested_steps;
                    settle_headless_presentation(result);
                    append_diagnostics(result.diagnostics,
                                       session().settle_profile_host_transaction(true));
                    if (result.disposition != noveltea::runtime::RuntimeInputDisposition::Failed)
                        result.disposition = noveltea::runtime::RuntimeInputDisposition::Handled;
                }
            }
        }
        if (!skip_settle) {
            presentation->set_text_locale(session().runtime_locale());
            settle_headless_presentation(result);
        }
        report.handled = result.disposition == noveltea::runtime::RuntimeInputDisposition::Handled;
        if (result.publication)
            final_publication = std::move(result.publication);
        report.events = std::move(result.events);
        report.diagnostics = std::move(result.diagnostics);

        // Every authored step ends at a settled semantic boundary. A zero-duration engine-time
        // advance drains deterministic runtime work without introducing sleeps or elapsed time, so
        // adding/removing expectations cannot change the state observed by the next authored input.
        auto settled = noveltea::runtime::RuntimeDispatchResult{};
        if (!skip_settle) {
            settled = session().dispatch(RuntimeInputMessage{AdvanceTimeInput{}});
            settle_headless_presentation(settled);
        }
        if (settled.publication)
            final_publication = std::move(settled.publication);
        report.events.insert(report.events.end(), std::make_move_iterator(settled.events.begin()),
                             std::make_move_iterator(settled.events.end()));
        report.diagnostics.insert(report.diagnostics.end(),
                                  std::make_move_iterator(settled.diagnostics.begin()),
                                  std::make_move_iterator(settled.diagnostics.end()));
        if (settled.disposition == noveltea::runtime::RuntimeInputDisposition::Failed)
            passed = false;
        if (!final_publication)
            return fail("Playback step completed without a runtime publication.");

        if (result.disposition == noveltea::runtime::RuntimeInputDisposition::Failed ||
            diagnostics_have_errors(report.diagnostics))
            passed = false;
        for (const auto& expectation : step.expectations) {
            auto expectation_report = noveltea::core::editor::evaluate_playback_expectation(
                expectation, session(), *final_publication, report.events, report.diagnostics);
            if (!expectation_report.passed)
                passed = false;
            report.expectations.push_back(std::move(expectation_report));
        }
        all_events.insert(all_events.end(), report.events.begin(), report.events.end());
        all_diagnostics.insert(all_diagnostics.end(), report.diagnostics.begin(),
                               report.diagnostics.end());
        steps.push_back(std::move(report));
    }

    auto settled = session().dispatch(RuntimeInputMessage{AdvanceTimeInput{}});
    settle_headless_presentation(settled);
    if (settled.publication)
        final_publication = std::move(settled.publication);
    all_events.insert(all_events.end(), settled.events.begin(), settled.events.end());
    all_diagnostics.insert(all_diagnostics.end(), settled.diagnostics.begin(),
                           settled.diagnostics.end());
    if (settled.disposition == noveltea::runtime::RuntimeInputDisposition::Failed ||
        diagnostics_have_errors(settled.diagnostics))
        passed = false;
    if (!final_publication)
        return fail("Playback completed without a final runtime publication.");
    for (const auto& expectation : typed_spec->final_expectations) {
        auto expectation_report = noveltea::core::editor::evaluate_playback_expectation(
            expectation, session(), *final_publication, all_events, all_diagnostics);
        if (!expectation_report.passed)
            passed = false;
        final_expectations.push_back(std::move(expectation_report));
    }
    const auto report_text = editor::encode_editor_playback_report_text(
        typed_spec->id, steps, final_expectations, *final_publication, passed);
    auto report = json_access::parse(report_text);
    if (!report)
        return fail("Playback report encoding failed.");
    return ok(Json::object({{"report", std::move(*report)}}));
}

noveltea::ShaderCompileOptions
shader_compile_options_from_json(const Json& json,
                                 std::vector<noveltea::ShaderCompileDiagnostic>& diagnostics)
{
    noveltea::ShaderCompileOptions options;
    if (!json.is_object())
        return options;

    options.project_root =
        filesystem_path_from_utf8(json_access::value_or(json, "projectRoot", std::string{}));
    options.output_root =
        filesystem_path_from_utf8(json_access::value_or(json, "outputRoot", std::string{}));
    options.cache_root =
        filesystem_path_from_utf8(json_access::value_or(json, "cacheRoot", std::string{}));
    options.engine_shader_root =
        filesystem_path_from_utf8(json_access::value_or(json, "engineShaderRoot", std::string{}));
    options.force_rebuild = json_access::value_or(json, "forceRebuild", false);
    if (const auto shard = json_access::value_or(json, "manifestShardPath", std::string{});
        !shard.empty())
        options.manifest_shard_path = filesystem_path_from_utf8(shard);
    if (const auto* overlays = json_access::member(json, "sourceOverlays");
        overlays && overlays->is_object())
        for (const auto& [path, bytes] : overlays->object_range())
            if (bytes.is_string())
                options.source_overlays.emplace(path, bytes.as<std::string>());
    if (const auto* deletions = json_access::member(json, "deletedSources");
        deletions && deletions->is_array())
        for (const auto& path : deletions->array_range())
            if (path.is_string())
                options.deleted_sources.insert(path.as<std::string>());

    std::vector<std::string> variant_names;
    if (auto* variants = json_access::member(json, "shaderVariants");
        variants && variants->is_array()) {
        for (const auto& variant : variants->array_range()) {
            if (variant.is_string())
                variant_names.push_back(json_access::get_or<std::string>(variant, {}));
        }
    }

    options.variants = noveltea::shader_compile_variants_from_names(variant_names, &diagnostics);
    return options;
}

PackageExportOptions export_options_from_json(const Json& json)
{
    PackageExportOptions options;
    if (!json.is_object())
        return options;
    const auto kind = json_access::value_or(json, "kind", std::string("runtime"));
    options.kind = kind == "editable" ? PackageExportKind::Editable : PackageExportKind::Runtime;
    options.project_name = json_access::value_or(json, "projectName", std::string{});
    options.project_version = json_access::value_or(json, "projectVersion", std::string{});
    options.created_by = json_access::value_or(json, "createdBy", std::string("noveltea-editor"));
    options.include_checksums = json_access::value_or(json, "includeChecksums", true);
    options.strip_shader_sources = json_access::value_or(json, "stripShaderSources", true);
    if (auto* display = json_access::member(json, "display"); display && display->is_object()) {
        options.display = *display;
    }
    if (auto* accessibility = json_access::member(json, "accessibility");
        accessibility && accessibility->is_object()) {
        options.accessibility = *accessibility;
    }
    if (auto* platform = json_access::member(json, "platform"); platform && platform->is_object()) {
        options.platform = *platform;
    }
    options.shader_asset_root =
        filesystem_path_from_utf8(json_access::value_or(json, "shaderAssetRoot", std::string{}));
    if (auto* metadata = json_access::member(json, "shaderMaterialMetadata"); metadata) {
        options.shader_material_metadata = *metadata;
    }
    if (auto* variants = json_access::member(json, "shaderVariants");
        variants && variants->is_array()) {
        for (const auto& variant : variants->array_range()) {
            if (variant.is_string())
                options.shader_variants.push_back(json_access::get_or<std::string>(variant, {}));
        }
    }
    if (auto* required = json_access::member(json, "requiredShaderBinaryPaths");
        required && required->is_array()) {
        for (const auto& path : required->array_range()) {
            if (path.is_string())
                options.required_shader_binary_paths.insert(
                    json_access::get_or<std::string>(path, {}));
        }
    }
    if (auto* required = json_access::member(json, "requiredSeekablePaths");
        required && required->is_array()) {
        for (const auto& path : required->array_range()) {
            if (path.is_string())
                options.required_seekable_paths.insert(json_access::get_or<std::string>(path, {}));
        }
    }
    if (auto* roots = json_access::member(json, "assetRoots"); roots && roots->is_array()) {
        for (const auto& root : roots->array_range()) {
            if (!root.is_object())
                continue;
            PackageExportAssetRoot asset_root;
            asset_root.root =
                filesystem_path_from_utf8(json_access::value_or(root, "root", std::string{}));
            asset_root.package_prefix = json_access::value_or(root, "packagePrefix", std::string{});
            options.asset_roots.push_back(std::move(asset_root));
        }
    }
    if (auto* entries = json_access::member(json, "fileEntries"); entries && entries->is_array()) {
        for (const auto& entry : entries->array_range()) {
            if (!entry.is_object())
                continue;
            PackageExportFileEntry file_entry;
            file_entry.source =
                filesystem_path_from_utf8(json_access::value_or(entry, "source", std::string{}));
            file_entry.package_path = json_access::value_or(entry, "packagePath", std::string{});
            file_entry.expected_sha256 =
                json_access::value_or(entry, "expectedSha256", std::string{});
            const auto storage = json_access::value_or(entry, "storage", std::string("auto"));
            if (storage == "stored")
                file_entry.storage = PackageExportStorage::Stored;
            else if (storage == "compressed")
                file_entry.storage = PackageExportStorage::Compressed;
            options.file_entries.push_back(std::move(file_entry));
        }
    }
    if (auto* entries = json_access::member(json, "textEntries"); entries && entries->is_array()) {
        for (const auto& entry : entries->array_range()) {
            if (!entry.is_object())
                continue;
            PackageExportTextEntry text_entry;
            text_entry.text = json_access::value_or(entry, "text", std::string{});
            text_entry.package_path = json_access::value_or(entry, "packagePath", std::string{});
            const auto storage = json_access::value_or(entry, "storage", std::string("auto"));
            if (storage == "stored")
                text_entry.storage = PackageExportStorage::Stored;
            else if (storage == "compressed")
                text_entry.storage = PackageExportStorage::Compressed;
            options.text_entries.push_back(std::move(text_entry));
        }
    }
    return options;
}

std::optional<std::filesystem::path> current_executable_directory()
{
#if defined(_WIN32)
    std::wstring buffer(32768, L'\0');
    const auto size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (size == 0 || size >= buffer.size())
        return std::nullopt;
    buffer.resize(size);
    return std::filesystem::path(std::move(buffer)).parent_path();
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    (void)_NSGetExecutablePath(nullptr, &size);
    if (size == 0)
        return std::nullopt;
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0)
        return std::nullopt;
    buffer.resize(std::strlen(buffer.c_str()));
    std::error_code error;
    const auto executable = std::filesystem::weakly_canonical(std::filesystem::path(buffer), error);
    if (error)
        return std::nullopt;
    return executable.parent_path();
#else
    std::error_code error;
    const auto executable = std::filesystem::read_symlink("/proc/self/exe", error);
    if (error)
        return std::nullopt;
    return executable.parent_path();
#endif
}

std::optional<std::filesystem::path> engine_worker_path()
{
    if (const char* override_path = std::getenv("NOVELTEA_ENGINE_WORKER");
        override_path != nullptr && *override_path != '\0') {
        const std::filesystem::path candidate(override_path);
        return std::filesystem::is_regular_file(candidate) ? std::optional{candidate}
                                                           : std::nullopt;
    }
    if (const auto directory = current_executable_directory()) {
#if defined(_WIN32)
        const auto candidate = *directory / "noveltea-engine-worker.exe";
#else
        const auto candidate = *directory / "noveltea-engine-worker";
#endif
        if (std::filesystem::is_regular_file(candidate))
            return candidate;
    }
    return std::nullopt;
}

struct UiTestRunnerProcessResult {
    int status = -1;
    std::string detail;
};

UiTestRunnerProcessResult run_ui_test_runner_process(const std::filesystem::path& runner,
                                                     const std::filesystem::path& input_path,
                                                     const std::filesystem::path& response_path,
                                                     const std::filesystem::path& output_path,
                                                     const std::function<bool()>& cancelled)
{
    constexpr auto timeout = std::chrono::seconds(120);
#if defined(_WIN32)
    const auto quote = [](const std::wstring& value) { return L"\"" + value + L"\""; };
    std::wstring command = quote(runner.native()) + L" " + quote(input_path.native()) + L" " +
                           quote(response_path.native());
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE output = CreateFileW(output_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) {
        const auto code = static_cast<int>(GetLastError());
        return {.status = -1,
                .detail = "CreateFileW for runner output failed: " +
                          std::error_code(code, std::system_category()).message()};
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = output;
    startup.hStdError = output;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(runner.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup, &process)) {
        const auto code = static_cast<int>(GetLastError());
        CloseHandle(output);
        return {.status = -1,
                .detail = "CreateProcessW failed: " +
                          std::error_code(code, std::system_category()).message()};
    }
    CloseHandle(output);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    auto wait = WaitForSingleObject(process.hProcess, 10);
    while (wait == WAIT_TIMEOUT && !(cancelled && cancelled()) &&
           std::chrono::steady_clock::now() < deadline)
        wait = WaitForSingleObject(process.hProcess, 10);
    if (wait == WAIT_TIMEOUT) {
        (void)TerminateProcess(process.hProcess, 124);
        (void)WaitForSingleObject(process.hProcess, INFINITE);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return {.status = 124,
                .detail = cancelled && cancelled() ? "cancelled" : "timed out after 120 seconds"};
    }
    DWORD exit_code = 0;
    const bool exited = wait == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (!exited) {
        const auto code = static_cast<int>(GetLastError());
        return {.status = -1,
                .detail = "WaitForSingleObject/GetExitCodeProcess failed: " +
                          std::error_code(code, std::system_category()).message()};
    }
    return {.status = static_cast<int>(exit_code), .detail = {}};
#else
    auto runner_text = filesystem_path_to_utf8(runner);
    auto input_text = filesystem_path_to_utf8(input_path);
    auto response_text = filesystem_path_to_utf8(response_path);
    char* arguments[] = {runner_text.data(), input_text.data(), response_text.data(), nullptr};
    FILE* output = std::fopen(output_path.c_str(), "wb");
    if (!output)
        return {.status = -1,
                .detail = "opening runner output failed: " +
                          std::error_code(errno, std::generic_category()).message()};
    posix_spawn_file_actions_t actions;
    const int initialized = posix_spawn_file_actions_init(&actions);
    if (initialized != 0) {
        std::fclose(output);
        return {.status = -1,
                .detail = "posix_spawn_file_actions_init failed: " +
                          std::error_code(initialized, std::generic_category()).message()};
    }
    const int output_fd = fileno(output);
    const int stdout_redirected =
        posix_spawn_file_actions_adddup2(&actions, output_fd, STDOUT_FILENO);
    const int stderr_redirected =
        stdout_redirected == 0
            ? posix_spawn_file_actions_adddup2(&actions, output_fd, STDERR_FILENO)
            : stdout_redirected;
    if (stdout_redirected != 0 || stderr_redirected != 0) {
        posix_spawn_file_actions_destroy(&actions);
        std::fclose(output);
        const int code = stdout_redirected != 0 ? stdout_redirected : stderr_redirected;
        return {.status = -1,
                .detail = "posix_spawn_file_actions_adddup2 failed: " +
                          std::error_code(code, std::generic_category()).message()};
    }
    pid_t process = 0;
    const int spawned =
        posix_spawn(&process, runner_text.c_str(), &actions, nullptr, arguments, environ);
    posix_spawn_file_actions_destroy(&actions);
    std::fclose(output);
    if (spawned != 0) {
        return {.status = -1,
                .detail = "posix_spawn failed: " +
                          std::error_code(spawned, std::generic_category()).message()};
    }
    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
        const auto waited = waitpid(process, &status, WNOHANG);
        if (waited == process)
            break;
        if (waited < 0 && errno != EINTR) {
            const int code = errno;
            return {.status = -1,
                    .detail = "waitpid failed: " +
                              std::error_code(code, std::generic_category()).message()};
        }
        if ((cancelled && cancelled()) || std::chrono::steady_clock::now() >= deadline) {
            (void)kill(process, SIGKILL);
            while (waitpid(process, &status, 0) < 0 && errno == EINTR) {}
            return {.status = 124,
                    .detail =
                        cancelled && cancelled() ? "cancelled" : "timed out after 120 seconds"};
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (WIFEXITED(status))
        return {.status = WEXITSTATUS(status), .detail = {}};
    if (WIFSIGNALED(status)) {
        const int signal = WTERMSIG(status);
        return {.status = 128 + signal, .detail = "terminated by signal " + std::to_string(signal)};
    }
    return {.status = -1, .detail = "runner ended without an exit code or terminating signal"};
#endif
}

Json run_external_ui_playback(const Json& request, const std::function<bool()>& cancelled = {})
{
    if (cancelled && cancelled())
        return fail("Runtime Test cancelled.");
    const auto runner = engine_worker_path();
    if (!runner)
        return fail("Runtime UI Test runner is unavailable.");

    static std::atomic_uint64_t sequence{0};
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() /
                      ("noveltea-ui-test-" + std::to_string(nonce) + "-" +
                       std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
    std::error_code error;
    if (!std::filesystem::create_directories(root, error) || error)
        return fail("Could not create Runtime UI Test request directory.");
    const auto input_path = root / "request.json";
    const auto response_path = root / "response.json";
    {
        std::ofstream input(input_path, std::ios::binary | std::ios::trunc);
        if (!input) {
            std::filesystem::remove_all(root, error);
            return fail("Could not write Runtime UI Test request.");
        }
        input << json_access::dump(request);
    }
#if !defined(_WIN32)
    std::filesystem::permissions(root, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace, error);
    error.clear();
    std::filesystem::permissions(
        input_path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace, error);
    error.clear();
#endif
    const auto output_path = root / "runner.log";
    const auto process =
        run_ui_test_runner_process(*runner, input_path, response_path, output_path, cancelled);
    if (cancelled && cancelled()) {
        std::filesystem::remove_all(root, error);
        return fail("Runtime Test cancelled.");
    }
    const auto response_text = read_file(response_path);
    if (!response_text) {
        auto message = "Runtime UI Test runner did not produce a response (status " +
                       std::to_string(process.status) + ")";
        if (!process.detail.empty())
            message += ": " + process.detail;
        message += ". Evidence retained at " + root.string() + " (runner output: runner.log).";
        return fail(std::move(message));
    }
    auto response = json_access::parse(*response_text);
    if (!response)
        return fail("Runtime UI Test runner returned malformed JSON. Evidence retained at " +
                    root.string() + " (runner output: runner.log).");
    std::filesystem::remove_all(root, error);
    return std::move(*response);
}

bool playback_report_has_execution_error(const Json& report)
{
    const auto* steps = json_access::member(report, "steps");
    if (!steps || !steps->is_array())
        return true;
    for (const auto& step : steps->array_range()) {
        if (!step.is_object())
            return true;
        const auto* diagnostics = json_access::member(step, "diagnostics");
        if (!diagnostics || !diagnostics->is_array())
            return true;
        for (const auto& diagnostic : diagnostics->array_range()) {
            const auto severity = json_access::value_or(diagnostic, "severity", std::string{});
            if (severity == "error" || severity == "fatal")
                return true;
        }
    }
    return false;
}

Json playback_report_error_diagnostics(const Json& report, std::string_view test_id)
{
    Json result = Json::array();
    const auto* steps = json_access::member(report, "steps");
    if (steps && steps->is_array()) {
        for (const auto& step : steps->array_range()) {
            if (!step.is_object())
                continue;
            const auto* diagnostics = json_access::member(step, "diagnostics");
            if (!diagnostics || !diagnostics->is_array())
                continue;
            for (const auto& diagnostic : diagnostics->array_range()) {
                if (!diagnostic.is_object())
                    continue;
                const auto severity = json_access::value_or(diagnostic, "severity", std::string{});
                if (severity == "error" || severity == "fatal")
                    result.push_back(diagnostic);
            }
        }
    }
    if (result.empty()) {
        result.push_back(
            Json::object({{"severity", "error"},
                          {"path", "/tests/" + std::string(test_id)},
                          {"message", "Native test execution did not complete successfully."}}));
    }
    return result;
}

Json suite_error_diagnostics(const Json& response, std::string_view test_id)
{
    if (auto* diagnostics = json_access::member(response, "diagnostics");
        diagnostics && diagnostics->is_array() && !diagnostics->empty())
        return *diagnostics;
    return Json::array({Json::object(
        {{"severity", "error"},
         {"path", "/tests/" + std::string(test_id)},
         {"message", json_access::value_or(response, "error",
                                           std::string("Native test execution failed."))}})});
}

Json run_test_suite_impl(const Json& request, bool immutable_resources = false,
                         const std::function<bool()>& cancelled = {},
                         const noveltea::tooling::RetainedTestProgress& progress = {})
{
    Json error_response;
    auto project = compiled_project_from_request(request, error_response);
    if (!project)
        return error_response;

    const auto* catalog_it = json_access::member(request, "catalog");
    if (!catalog_it || !catalog_it->is_object() ||
        json_access::value_or(*catalog_it, "schema", std::string{}) !=
            "noveltea.runtime-test-catalog")
        return fail("Request requires current lowered test catalog.");
    const auto* entries_it = json_access::member(*catalog_it, "entries");
    if (!entries_it || !entries_it->is_array())
        return fail("Lowered test catalog requires entries.");

    std::vector<Json> entries(entries_it->array_range().begin(), entries_it->array_range().end());
    std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        return json_access::value_or(left, "id", std::string{}) <
               json_access::value_or(right, "id", std::string{});
    });

    const bool has_runnable = std::any_of(entries.begin(), entries.end(), [](const auto& entry) {
        return json_access::value_or(entry, "status", std::string{}) == "runnable";
    });
    if (has_runnable) {
        Json preflight_request = Json::object({
            {"project", *project},
            {"spec", Json::object({{"schema", "noveltea.editor.playback"},
                                   {"version", 1},
                                   {"id", "__suite_preflight__"},
                                   {"steps", Json::array()},
                                   {"finalExpectations", Json::array()}})},
        });
        if (auto* root = json_access::member(request, "projectRoot"); root)
            preflight_request["projectRoot"] = *root;
        if (auto* sources = json_access::member(request, "projectTextSources"); sources)
            preflight_request["projectTextSources"] = *sources;
        if (auto* shader_metadata = json_access::member(request, "shaderMaterialMetadata");
            shader_metadata)
            preflight_request["shaderMaterialMetadata"] = *shader_metadata;
        if (auto* media = json_access::member(request, "preparedMediaManifest"); media)
            preflight_request["preparedMediaManifest"] = *media;
        if (auto* models = json_access::member(request, "preparedModelEntries"); models)
            preflight_request["preparedModelEntries"] = *models;
        if (auto* audio = json_access::member(request, "preparedAudioPaths"); audio)
            preflight_request["preparedAudioPaths"] = *audio;
        if (auto* variants = json_access::member(request, "shaderVariants"); variants)
            preflight_request["shaderVariants"] = *variants;
        const auto preflight =
            run_compiled_playback(preflight_request, immutable_resources, cancelled);
        if (!json_access::value_or(preflight, "ok", false))
            return preflight;
        const auto* preflight_report = json_access::member(preflight, "report");
        if (!preflight_report || !json_access::value_or(*preflight_report, "passed", false))
            return compiled_project_admission_failure(
                "Compiled runtime startup failed during suite preflight.");
    }

    Json report_entries = Json::array();
    std::string previous_id;
    std::size_t passed = 0, failed = 0, blocked = 0, errors = 0;
    for (const auto& entry : entries) {
        if (cancelled && cancelled())
            return fail("Runtime Test cancelled.");
        const auto id = json_access::value_or(entry, "id", std::string{});
        if (id.empty() || id == previous_id)
            return fail("Lowered test catalog contains invalid or duplicate test IDs.");
        previous_id = id;
        if (progress)
            progress(report_entries.size(), entries.size(), id);
        const auto status = json_access::value_or(entry, "status", std::string{});
        if (status == "blocked") {
            auto diagnostics = json_access::value_or(entry, "diagnostics", Json(Json::array()));
            if (!diagnostics.is_array() || diagnostics.empty())
                return fail("Blocked test catalog entry requires diagnostics.");
            report_entries.push_back(Json::object({{"id", id},
                                                   {"runner", nullptr},
                                                   {"status", "blocked"},
                                                   {"diagnostics", std::move(diagnostics)}}));
            ++blocked;
            continue;
        }
        if (status != "runnable")
            return fail("Lowered test catalog entry has unknown status.");
        const auto runner = json_access::value_or(entry, "runner", std::string{});
        const auto* spec = json_access::member(entry, "spec");
        if ((runner != "runtime" && runner != "runtime-ui") || !spec)
            return fail("Runnable test catalog entry is incomplete.");

        Json single_request = Json::object({{"project", *project}, {"spec", *spec}});
        if (json_access::value_or(request, "verifySpatial", false))
            single_request["verifySpatial"] = true;
        if (auto* root = json_access::member(request, "projectRoot"); root)
            single_request["projectRoot"] = *root;
        if (auto* sources = json_access::member(request, "projectTextSources"); sources)
            single_request["projectTextSources"] = *sources;
        if (auto* shader_metadata = json_access::member(request, "shaderMaterialMetadata");
            shader_metadata)
            single_request["shaderMaterialMetadata"] = *shader_metadata;
        if (auto* media = json_access::member(request, "preparedMediaManifest"); media)
            single_request["preparedMediaManifest"] = *media;
        if (auto* models = json_access::member(request, "preparedModelEntries"); models)
            single_request["preparedModelEntries"] = *models;
        if (auto* audio = json_access::member(request, "preparedAudioPaths"); audio)
            single_request["preparedAudioPaths"] = *audio;
        if (auto* variants = json_access::member(request, "shaderVariants"); variants)
            single_request["shaderVariants"] = *variants;
        if (immutable_resources)
            single_request["useCompiledDefaultLocale"] = true;
        const auto response =
            runner == "runtime-ui"
                ? run_external_ui_playback(single_request, cancelled)
                : run_compiled_playback(single_request, immutable_resources, cancelled);
        if (!json_access::value_or(response, "ok", false) || !response.contains("report")) {
            report_entries.push_back(
                Json::object({{"id", id},
                              {"runner", runner},
                              {"status", "error"},
                              {"diagnostics", suite_error_diagnostics(response, id)}}));
            ++errors;
            continue;
        }
        const auto& playback_report = response["report"];
        const bool execution_error = playback_report_has_execution_error(playback_report);
        const bool test_passed = json_access::value_or(playback_report, "passed", false);
        const auto result_status = execution_error ? "error" : test_passed ? "passed" : "failed";
        Json report_entry = Json::object({{"id", id},
                                          {"runner", runner},
                                          {"status", result_status},
                                          {"report", playback_report}});
        if (execution_error)
            report_entry["diagnostics"] = playback_report_error_diagnostics(playback_report, id);
        report_entries.push_back(std::move(report_entry));
        if (execution_error)
            ++errors;
        else if (test_passed)
            ++passed;
        else
            ++failed;
    }

    const auto total = entries.size();
    if (progress)
        progress(total, total, {});
    return ok(Json::object({{"success", failed == 0 && errors == 0},
                            {"report", Json::object({{"schema", "noveltea.test-suite-report"},
                                                     {"counts", Json::object({{"total", total},
                                                                              {"passed", passed},
                                                                              {"failed", failed},
                                                                              {"blocked", blocked},
                                                                              {"error", errors}})},
                                                     {"entries", std::move(report_entries)}})}}));
}

Json run_command(std::string_view command, const Json& request)
{
    if (command == "run-test") {
        return run_compiled_playback(request);
    }

    if (command == "run-test-suite") {
        return run_test_suite_impl(request);
    }

    if (command == "run-ui-test") {
        return run_external_ui_playback(request);
    }

    if (command == "compile-shaders") {
        const auto* shader_project = json_access::member(request, "shaderProject");
        if (!shader_project || !shader_project->is_object())
            return fail("Request requires shaderProject.");

        std::vector<noveltea::ShaderCompileDiagnostic> variant_diagnostics;
        auto options = shader_compile_options_from_json(
            json_access::value_or(request, "options", Json(Json::object())), variant_diagnostics);
        noveltea::ShaderCompilerService compiler;

        if (json_access::value_or(*shader_project, "schema", std::string{}) !=
            "noveltea.shader-source-programs")
            return fail("Shader compilation requires canonical source-program input.");

        const auto* programs_it = json_access::member(*shader_project, "programs");
        if (!programs_it || !programs_it->is_object())
            return fail("Shader source-program request requires programs.");

        const auto parse_shader_output =
            [](const Json& value) -> std::optional<noveltea::MaterialShaderOutput> {
            const auto* field = json_access::member(value, "shaderOutput");
            if (!field)
                return noveltea::MaterialShaderOutput::Sdr;
            const auto text = json_access::get<std::string_view>(*field);
            if (text == "sdr")
                return noveltea::MaterialShaderOutput::Sdr;
            if (text == "sdr-and-linear-hdr")
                return noveltea::MaterialShaderOutput::SdrAndLinearHdr;
            return std::nullopt;
        };

        if (json_access::value_or(request, "perProgramResults", false)) {
            Json per_program = Json::object();
            for (const auto& [program, value] : programs_it->object_range()) {
                if (!value.is_object())
                    return fail("Shader source-program entry must be an object.");
                const auto shader_output = parse_shader_output(value);
                if (!shader_output)
                    return fail("Shader source-program shaderOutput must be sdr or "
                                "sdr-and-linear-hdr.");
                noveltea::ShaderSourceProgramRequest source_request{
                    .vertex_source = json_access::value_or(value, "vertexSource", std::string{}),
                    .fragment_source =
                        json_access::value_or(value, "fragmentSource", std::string{}),
                    .varying_definition =
                        json_access::value_or(value, "varyingDefinition", std::string{}),
                    .interface_contract =
                        json_access::value_or(value, "interfaceContract", std::string{}),
                    .interface_fingerprint =
                        json_access::value_or(value, "interfaceFingerprint", std::string{}),
                    .shader_output = *shader_output,
.parameter_lut = json_access::value_or(value, "parameterLut", false),
                };
                auto result = compiler.compile_source_program(source_request, options);
                std::vector<noveltea::ShaderCompileDiagnostic> program_diagnostics =
                    variant_diagnostics;
                program_diagnostics.insert(program_diagnostics.end(), result.diagnostics.begin(),
                                           result.diagnostics.end());
                per_program[program] = Json::object(
                    {{"ok", true},
                     {"success", variant_diagnostics.empty() && result.success()},
                     {"outputs", source_program_outputs_to_json(program, result)},
                     {"diagnostics", shader_compile_diagnostics_to_json(program_diagnostics)}});
            }
            return ok(Json::object({{"results", std::move(per_program)}}));
        }

        Json outputs = Json::array();
        std::vector<noveltea::ShaderCompileDiagnostic> diagnostics = std::move(variant_diagnostics);
        bool success = diagnostics.empty();
        for (const auto& [program, value] : programs_it->object_range()) {
            if (!value.is_object())
                return fail("Shader source-program entry must be an object.");
            const auto shader_output = parse_shader_output(value);
            if (!shader_output)
                return fail("Shader source-program shaderOutput must be sdr or "
                            "sdr-and-linear-hdr.");
            noveltea::ShaderSourceProgramRequest source_request{
                .vertex_source = json_access::value_or(value, "vertexSource", std::string{}),
                .fragment_source = json_access::value_or(value, "fragmentSource", std::string{}),
                .varying_definition =
                    json_access::value_or(value, "varyingDefinition", std::string{}),
                .interface_contract =
                    json_access::value_or(value, "interfaceContract", std::string{}),
                .interface_fingerprint =
                    json_access::value_or(value, "interfaceFingerprint", std::string{}),
                .shader_output = *shader_output,
.parameter_lut = json_access::value_or(value, "parameterLut", false),
            };
            auto result = compiler.compile_source_program(source_request, options);
            success = success && result.success();
            auto serialized = source_program_outputs_to_json(program, result);
            for (auto& output : serialized.array_range())
                outputs.push_back(std::move(output));
            diagnostics.insert(diagnostics.end(), result.diagnostics.begin(),
                               result.diagnostics.end());
        }
        return ok(Json::object({{"success", success},
                                {"outputs", std::move(outputs)},
                                {"diagnostics", shader_compile_diagnostics_to_json(diagnostics)}}));
    }

    if (command == "compiled-project-features") {
        Json error_response;
        std::set<std::string> features;
        if (!compiled_project_from_request(request, error_response, &features))
            return error_response;
        return ok(Json::object({{"requiredFeatures", features}}));
    }

    if (command == "export-package") {
        Json error_response;
        auto project = compiled_project_from_request(request, error_response);
        if (!project)
            return error_response;
        const auto output = json_access::value_or(request, "outputPath", std::string{});
        if (output.empty())
            return fail("Request requires outputPath.");
        const auto options = export_options_from_json(
            json_access::value_or(request, "options", Json(Json::object())));
        auto certified = certify_compiled_export(*project, options);
        if (!certified)
            return fail("Compiled project export readiness failed.",
                        compiled_diagnostics_to_json(certified.error()));
        auto result = ProjectPackageWriter::write_to_file(
            *project, filesystem_path_from_utf8(output), options);
        return ok(Json::object({{"success", result.success},
                                {"diagnostics", export_diagnostics_to_json(result.diagnostics)},
                                {"manifest", result.manifest},
                                {"byteCount", result.byte_count},
                                {"checksums", result.checksums}}));
    }

    return fail("Unknown command.");
}

} // namespace

namespace noveltea::tooling {

NativeOperationResult inspect_font(std::string_view request_json)
{
    const auto request = json_access::parse(request_json);
    const auto path =
        request ? json_access::member_as<std::string>(*request, "path") : std::nullopt;
    if (!path)
        return {
            .exit_code = 1,
            .response_json = json_access::dump(Json::object(
                {{"ok", false}, {"error", "Font inspection requires an absolute file path."}}))};
    const auto inspected = inspect_font_file(*path);
    if (!inspected.error.empty())
        return {.exit_code = 1,
                .response_json =
                    json_access::dump(Json::object({{"ok", false}, {"error", inspected.error}}))};
    return {.exit_code = 0,
            .response_json = json_access::dump(
                Json::object({{"ok", true}, {"glyphCount", inspected.glyph_count}}))};
}

namespace {

NativeOperationResult invoke_json_operation(std::string_view command, std::string_view request_json)
{
    const auto request = request_json.empty() ? std::optional<Json>{Json::object()}
                                              : json_access::parse(request_json);
    if (!request) {
        return {.exit_code = 1, .response_json = json_access::dump(fail("Malformed request JSON"))};
    }
    auto response = run_command(command, *request);
    return {.exit_code = json_access::value_or(response, "ok", false) ? 0 : 1,
            .response_json = json_access::dump(response)};
}

std::uint64_t copy_result(const NativeOperationResult& result, std::uint8_t* response,
                          std::uint64_t response_capacity)
{
    const auto required = static_cast<std::uint64_t>(result.response_json.size());
    if (response != nullptr && response_capacity >= required && required != 0) {
        std::memcpy(response, result.response_json.data(), static_cast<std::size_t>(required));
    }
    return required;
}

std::string_view request_view(const std::uint8_t* request, std::uint64_t request_size)
{
    if (request == nullptr || request_size == 0)
        return {};
    return {reinterpret_cast<const char*>(request), static_cast<std::size_t>(request_size)};
}

} // namespace

NativeOperationResult compile_shaders(std::string_view request_json)
{
    return invoke_json_operation("compile-shaders", request_json);
}

NativeOperationResult run_headless_test(std::string_view request_json)
{
    return invoke_json_operation("run-test", request_json);
}

NativeOperationResult run_test_suite(std::string_view request_json)
{
    return invoke_json_operation("run-test-suite", request_json);
}

NativeOperationResult run_ui_test(std::string_view request_json)
{
    return invoke_json_operation("run-ui-test", request_json);
}

Json run_retained_artifact_test(const std::filesystem::path& artifact_root,
                                const Json& shader_variants, const Json& catalog,
                                const Json& test_id, const std::function<bool()>& cancelled,
                                const RetainedTestProgress& progress)
{
    const auto gameplay = read_file(artifact_root / "gameplay.json");
    if (!gameplay)
        return fail("Retained compiled Project is unavailable.");
    const auto resources = artifact_root / "resources";
    const auto parsed_gameplay = json_access::parse(*gameplay);
    if (!parsed_gameplay)
        return fail("Retained compiled Project is malformed.");
    Json request = Json::object({{"project", *parsed_gameplay},
                                 {"projectRoot", filesystem_path_to_utf8(resources)},
                                 {"shaderVariants", shader_variants}});
    if (std::filesystem::exists(artifact_root / "shader-materials.json")) {
        const auto metadata = read_file(artifact_root / "shader-materials.json");
        if (!metadata)
            return fail("Retained shader metadata is unavailable.");
        const auto parsed_metadata = json_access::parse(*metadata);
        if (!parsed_metadata || !parsed_metadata->is_object())
            return fail("Retained shader metadata is malformed.");
        request["shaderMaterialMetadata"] = *parsed_metadata;
    }
    const auto media_path = resources / "assets/.prepared-media/manifest.json";
    if (std::filesystem::exists(media_path)) {
        const auto media = read_file(media_path);
        if (!media)
            return fail("Retained prepared media is unavailable.");
        request["preparedMediaManifest"] = *media;
    }
    if (test_id.is_null()) {
        request["catalog"] = catalog;
        return run_test_suite_impl(request, true, cancelled, progress);
    }
    const auto& entries = catalog.at("entries");
    const auto found = std::find_if(entries.array_range().begin(), entries.array_range().end(),
                                    [&](const auto& entry) { return entry.at("id") == test_id; });
    if (found == entries.array_range().end() || found->at("status") != "runnable")
        return fail("Retained Test is not runnable.");
    request["spec"] = found->at("spec");
    if (progress)
        progress(0, 1, found->at("id").as_string_view());
    if (found->at("runner") == "runtime-ui")
        request["useCompiledDefaultLocale"] = true;
    auto response = found->at("runner") == "runtime-ui"
                        ? run_external_ui_playback(request, cancelled)
                        : run_compiled_playback(request, true, cancelled);
    if (progress && !(cancelled && cancelled()))
        progress(1, 1, {});
    return response;
}

NativeOperationResult export_package(std::string_view request_json)
{
    return invoke_json_operation("export-package", request_json);
}

NativeOperationResult invoke_legacy_command(std::string_view command, std::string_view request_json)
{
    return invoke_json_operation(command, request_json);
}

} // namespace noveltea::tooling

extern "C" std::uint64_t noveltea_tooling_compile_shaders_json(const std::uint8_t* request,
                                                               std::uint64_t request_size,
                                                               std::uint8_t* response,
                                                               std::uint64_t response_capacity)
{
    return noveltea::tooling::copy_result(
        noveltea::tooling::compile_shaders(noveltea::tooling::request_view(request, request_size)),
        response, response_capacity);
}

extern "C" std::uint64_t noveltea_tooling_run_headless_test_json(const std::uint8_t* request,
                                                                 std::uint64_t request_size,
                                                                 std::uint8_t* response,
                                                                 std::uint64_t response_capacity)
{
    return noveltea::tooling::copy_result(
        noveltea::tooling::run_headless_test(
            noveltea::tooling::request_view(request, request_size)),
        response, response_capacity);
}

extern "C" std::uint64_t noveltea_tooling_run_test_suite_json(const std::uint8_t* request,
                                                              std::uint64_t request_size,
                                                              std::uint8_t* response,
                                                              std::uint64_t response_capacity)
{
    return noveltea::tooling::copy_result(
        noveltea::tooling::run_test_suite(noveltea::tooling::request_view(request, request_size)),
        response, response_capacity);
}

extern "C" std::uint64_t noveltea_tooling_run_ui_test_json(const std::uint8_t* request,
                                                           std::uint64_t request_size,
                                                           std::uint8_t* response,
                                                           std::uint64_t response_capacity)
{
    return noveltea::tooling::copy_result(
        noveltea::tooling::run_ui_test(noveltea::tooling::request_view(request, request_size)),
        response, response_capacity);
}

extern "C" std::uint64_t
noveltea_tooling_compiled_project_features_json(const std::uint8_t* request,
                                                std::uint64_t request_size, std::uint8_t* response,
                                                std::uint64_t response_capacity)
{
    return noveltea::tooling::copy_result(
        noveltea::tooling::invoke_json_operation(
            "compiled-project-features", noveltea::tooling::request_view(request, request_size)),
        response, response_capacity);
}

extern "C" std::uint64_t noveltea_tooling_export_package_json(const std::uint8_t* request,
                                                              std::uint64_t request_size,
                                                              std::uint8_t* response,
                                                              std::uint64_t response_capacity)
{
    return noveltea::tooling::copy_result(
        noveltea::tooling::export_package(noveltea::tooling::request_view(request, request_size)),
        response, response_capacity);
}

extern "C" std::uint64_t
noveltea_tooling_validate_font_coverage_json(const std::uint8_t* request,
                                             std::uint64_t request_size, std::uint8_t* response,
                                             std::uint64_t response_capacity)
{
    return noveltea::tooling::copy_result(
        noveltea::tooling::validate_font_coverage(
            noveltea::tooling::request_view(request, request_size)),
        response, response_capacity);
}

extern "C" std::uint64_t noveltea_tooling_inspect_font_json(const std::uint8_t* request,
                                                            std::uint64_t request_size,
                                                            std::uint8_t* response,
                                                            std::uint64_t response_capacity)
{
    return noveltea::tooling::copy_result(
        noveltea::tooling::inspect_font(noveltea::tooling::request_view(request, request_size)),
        response, response_capacity);
}

extern "C" std::int32_t noveltea_tooling_shaderc(std::int32_t argc, const char* const* argv)
{
    return bgfx::compileShader(argc, const_cast<const char**>(argv));
}

extern "C" std::int32_t noveltea_tooling_texturec(std::int32_t argc, const char* const* argv)
{
    return noveltea_bimg_texturec_main(argc, const_cast<const char**>(argv));
}

extern "C" std::uint64_t noveltea_tooling_texturec_json(const std::uint8_t* request,
                                                        std::uint64_t request_size,
                                                        std::uint8_t* response,
                                                        std::uint64_t response_capacity)
{
    const auto input = noveltea::tooling::request_view(request, request_size);
    const auto parsed = json_access::parse(input);
    if (!parsed || !parsed->is_array()) {
        return noveltea::tooling::copy_result(
            {.exit_code = 2, .response_json = R"({"exitCode":2})"}, response, response_capacity);
    }
    std::vector<std::string> storage;
    storage.reserve(parsed->size() + 1);
    storage.emplace_back("texturec");
    for (const auto& value : parsed->array_range()) {
        if (!value.is_string()) {
            return noveltea::tooling::copy_result(
                {.exit_code = 2, .response_json = R"({"exitCode":2})"}, response,
                response_capacity);
        }
        storage.push_back(value.as<std::string>());
    }
    std::vector<const char*> argv;
    argv.reserve(storage.size());
    for (const auto& value : storage)
        argv.push_back(value.c_str());
    const auto exit_code = noveltea_bimg_texturec_main(static_cast<int>(argv.size()), argv.data());
    std::fflush(stdout);
    std::fflush(stderr);
    return noveltea::tooling::copy_result(
        {.exit_code = exit_code,
         .response_json = json_access::dump(Json::object({{"exitCode", exit_code}}))},
        response, response_capacity);
}

extern "C" std::uint64_t noveltea_tooling_shaderc_json(const std::uint8_t* request,
                                                       std::uint64_t request_size,
                                                       std::uint8_t* response,
                                                       std::uint64_t response_capacity)
{
    const auto input = noveltea::tooling::request_view(request, request_size);
    const auto parsed = json_access::parse(input);
    if (!parsed || !parsed->is_array()) {
        return noveltea::tooling::copy_result(
            {.exit_code = 2, .response_json = R"({"exitCode":2})"}, response, response_capacity);
    }
    std::vector<std::string> storage;
    storage.reserve(parsed->size() + 1);
    storage.emplace_back("shaderc");
    for (const auto& value : parsed->array_range()) {
        if (!value.is_string()) {
            return noveltea::tooling::copy_result(
                {.exit_code = 2, .response_json = R"({"exitCode":2})"}, response,
                response_capacity);
        }
        storage.push_back(value.as<std::string>());
    }
    std::vector<const char*> argv;
    argv.reserve(storage.size());
    for (const auto& value : storage)
        argv.push_back(value.c_str());
    const auto exit_code = bgfx::compileShader(static_cast<int>(argv.size()), argv.data());
    std::fflush(stdout);
    std::fflush(stderr);
    return noveltea::tooling::copy_result(
        {.exit_code = exit_code,
         .response_json = json_access::dump(Json::object({{"exitCode", exit_code}}))},
        response, response_capacity);
}
