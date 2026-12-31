#include "noveltea/core/compiled_package.hpp"

#include "noveltea/core/package_export.hpp"
#include "noveltea/core/prepared_speech.hpp"
#include "noveltea/core/rich_text.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/render/shader_manifest.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace noveltea::core {
namespace {

bool is_valid_sha256(const std::string& candidate)
{
    return candidate.size() == 64 && std::all_of(candidate.begin(), candidate.end(), [](char ch) {
               return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
           });
}

std::string normalized_package_path(std::string_view path)
{
    constexpr std::string_view prefix = "project:/";
    return path.starts_with(prefix) ? std::string(path.substr(prefix.size())) : std::string(path);
}

void add_assembly_error(Diagnostics& diagnostics, std::string code, std::string message,
                        std::string pointer)
{
    diagnostics.push_back(Diagnostic{.code = std::move(code),
                                     .message = std::move(message),
                                     .severity = ErrorSeverity::Error,
                                     .source_path = "manifest.json",
                                     .json_pointer = std::move(pointer)});
}

template<class Id, class Collection>
void index_collection(std::unordered_map<Id, std::size_t>& indexes, const Collection& collection,
                      auto&& id)
{
    for (std::size_t index = 0; index < collection.size(); ++index)
        indexes.emplace(id(collection[index]), index);
}

void collect_material_ids(const CompiledProject& project, std::unordered_set<std::string>& ids)
{
    const auto add = [&](const std::optional<MaterialId>& material) {
        if (material)
            ids.insert(material->text());
    };
    for (const auto& layout : project.layouts())
        for (const auto& application : layout.dependencies.materials)
            ids.insert(application.material.text());
    const auto add_character = [&](const compiled::CharacterDefinition& character) {
        for (const auto& profile : character.profiles) {
            if (profile.model)
                for (const auto& [slot, application] : profile.model->material_overrides) {
                    (void)slot;
                    ids.insert(application.material.text());
                }
            for (const auto& pose : profile.poses)
                for (const auto& layer : pose.layers)
                    add(layer.material);
        }
        const auto add_overrides = [&](const auto& semantic) {
            for (const auto& profile : semantic.profiles) {
                if (profile.model)
                    for (const auto& [slot, application] : profile.model->material_overrides) {
                        (void)slot;
                        ids.insert(application.material.text());
                    }
                for (const auto& layer : profile.layers)
                    if (layer.material.specified)
                        add(layer.material.value);
            }
        };
        for (const auto& expression : character.expressions)
            add_overrides(expression);
        for (const auto& appearance : character.appearances)
            add_overrides(appearance);
    };
    for (const auto& character : project.characters())
        add_character(character);
    for (const auto& archetype : project.archetypes())
        if (const auto* character =
                std::get_if<compiled::CharacterDefinition>(&archetype.configuration);
            character && std::ranges::any_of(character->profiles, [](const auto& profile) {
                return profile.model.has_value();
            }))
            add_character(*character);
    add(project.settings().room_navigation_transition.material);
    for (const auto& room : project.rooms()) {
        add(room.background.material);
        for (const auto& exit : room.exits)
            if (exit.transition)
                add(exit.transition->material);
    }
    for (const auto& interactable : project.interactables())
        add(interactable.presentation.material);
    for (const auto& instance : project.interactable_instances())
        add(instance.material_override);
    for (const auto& scene : project.scenes()) {
        if (const auto* blank = std::get_if<compiled::BlankSceneStage>(&scene.stage))
            add(blank->background.material);
        for (const auto& instruction : scene.program.instructions) {
            if (const auto* background =
                    std::get_if<compiled::SetBackgroundInstruction>(&instruction))
                add(background->background.material);
            else if (const auto* postprocess =
                         std::get_if<compiled::PostprocessEffectInstruction>(&instruction))
                add(postprocess->material);
        }
    }
}

void validate_active_text_value(std::string_view value, std::string path,
                                const CompiledProject& project,
                                const ShaderMaterialProject& shader_materials,
                                Diagnostics& diagnostics)
{
    RichTextParseOptions options;
    options.validate_reference =
        [&](std::string_view kind, std::string_view id,
            const std::vector<RichTextMaterialAttribute>&) -> std::optional<std::string> {
        if (kind != "icon")
            return std::nullopt;
        const auto asset_id = AssetId::create(std::string(id));
        const auto* asset = asset_id ? project.find_asset(*asset_id.value_if()) : nullptr;
        if (!asset || asset->kind != compiled::AssetKind::Image)
            return "Inline icon must reference an Image Asset.";
        return std::nullopt;
    };
    auto document = parse_rich_text(value, options);
    for (const auto& diagnostic : document.diagnostics) {
        if (diagnostic.severity != ErrorSeverity::Error)
            continue;
        add_assembly_error(diagnostics, diagnostic.code,
                           "Invalid ActiveText markup: " + diagnostic.message,
                           path + diagnostic.json_pointer);
    }
    for (const auto& diagnostic :
         resolve_active_text_material_occurrences(shader_materials, document)) {
        if (diagnostic.severity != MaterialDiagnosticSeverity::Error)
            continue;
        add_assembly_error(diagnostics,
                           "runtime_package.active_text_" + std::string(to_string(diagnostic.code)),
                           diagnostic.message, path + diagnostic.path);
    }
}

void validate_localized_active_text(const CompiledProject& project,
                                    const ShaderMaterialProject& shader_materials,
                                    Diagnostics& diagnostics)
{
    for (std::size_t catalog_index = 0; catalog_index < project.localization().catalogs.size();
         ++catalog_index) {
        const auto& catalog = project.localization().catalogs[catalog_index];
        for (std::size_t entry_index = 0; entry_index < catalog.entries.size(); ++entry_index) {
            const auto& entry = catalog.entries[entry_index];
            if (!project.is_active_text_message(entry.message_id))
                continue;
            const std::string entry_path = "/localization/catalogs/" +
                                           std::to_string(catalog_index) + "/entries/" +
                                           std::to_string(entry_index);
            validate_active_text_value(entry.value, entry_path + "/value", project,
                                       shader_materials, diagnostics);
            if (!entry.pattern)
                continue;
            for (std::size_t node_index = 0; node_index < entry.pattern->nodes.size();
                 ++node_index) {
                const auto& node = entry.pattern->nodes[node_index];
                if (node.kind != compiled::MessagePatternNodeKind::Text)
                    continue;
                validate_active_text_value(node.text,
                                           entry_path + "/pattern/nodes/" +
                                               std::to_string(node_index) + "/text",
                                           project, shader_materials, diagnostics);
            }
        }
    }
}

void collect_hotspot_material_ids(const CompiledProject& project,
                                  std::unordered_set<std::string>& ids)
{
    const auto add = [&](const compiled::HotspotHighlight& highlight) {
        if (const auto* material = std::get_if<compiled::MaterialHotspotHighlight>(&highlight))
            ids.insert(material->material.text());
    };
    for (const auto& room : project.rooms())
        for (const auto& hotspot : room.hotspots)
            add(hotspot.highlight);
    for (const auto& interactable : project.interactables()) {
        for (const auto& region : interactable.presentation.input_regions)
            add(region.highlight);
    }
    for (const auto& archetype : project.archetypes())
        if (const auto* definition =
                std::get_if<compiled::InteractableDefinition>(&archetype.configuration))
            for (const auto& region : definition->presentation.input_regions)
                add(region.highlight);
    if (const auto* spatial = project.spatial()) {
        const auto nodes = [&](const auto& self, const std::vector<StageNode>& values) -> void {
            for (const auto& node : values) {
                for (const auto& attachment : node.attachments)
                    if (const auto* region = std::get_if<InputRegion>(&attachment))
                        add(region->highlight);
                self(self, node.children);
            }
        };
        for (const auto& [_, stage] : spatial->stages)
            nodes(nodes, stage.nodes);
        for (const auto& [_, composition] : spatial->compositions)
            nodes(nodes, composition.nodes);
    }
}

} // namespace

std::vector<std::string> PreparedVideo::file_paths() const
{
    std::vector<std::string> paths{browser_video.path};
    if (alpha_webp)
        paths.push_back(alpha_webp->path);
    if (mask_alpha_webp)
        paths.push_back(mask_alpha_webp->path);
    if (cinematic_audio)
        paths.push_back(cinematic_audio->path);
    for (const auto& subtitle : cinematic_subtitles)
        paths.push_back(subtitle.path);
    return paths;
}

const compiled::AssetResource*
PreparedResourceRegistries::find_asset(const AssetId& id) const noexcept
{
    if (!project)
        return nullptr;
    const auto found = asset_indexes.find(id);
    return found == asset_indexes.end() || found->second >= project->assets().size()
               ? nullptr
               : &project->assets()[found->second];
}

const compiled::LayoutResource*
PreparedResourceRegistries::find_layout(const LayoutId& id) const noexcept
{
    if (!project)
        return nullptr;
    const auto found = layout_indexes.find(id);
    return found == layout_indexes.end() || found->second >= project->layouts().size()
               ? nullptr
               : &project->layouts()[found->second];
}

const compiled::ScriptResource*
PreparedResourceRegistries::find_script(const ScriptId& id) const noexcept
{
    if (!project)
        return nullptr;
    const auto found = script_indexes.find(id);
    return found == script_indexes.end() || found->second >= project->scripts().size()
               ? nullptr
               : &project->scripts()[found->second];
}

const MaterialDefinition*
PreparedResourceRegistries::find_material(const MaterialId& id) const noexcept
{
    if (!shader_materials)
        return nullptr;
    const auto found = material_indexes.find(id.text());
    return found == material_indexes.end() || found->second >= shader_materials->materials.size()
               ? nullptr
               : &shader_materials->materials[found->second];
}

const compiled::AssetResource*
PreparedResourceRegistries::find_asset_by_alias(std::string_view alias) const noexcept
{
    if (!project)
        return nullptr;
    const auto found = asset_aliases.find(std::string(alias));
    return found == asset_aliases.end() || found->second >= project->assets().size()
               ? nullptr
               : &project->assets()[found->second];
}

LoadedCompiledPackage::LoadedCompiledPackage(CompiledProject project,
                                             RuntimePackageManifest manifest,
                                             std::optional<ShaderMaterialProject> shader_materials,
                                             PreparedResourceRegistries resources,
                                             PreparedMediaCatalog prepared_media,
                                             bool allow_deferred_videos)
    : m_project(std::move(project)), m_manifest(std::move(manifest)),
      m_shader_materials(std::move(shader_materials)), m_resources(std::move(resources)),
      m_prepared_media(std::move(prepared_media)), m_allow_deferred_videos(allow_deferred_videos)
{
    rebind_registries();
}

LoadedCompiledPackage::LoadedCompiledPackage(LoadedCompiledPackage&& other) noexcept
    : m_project(std::move(other.m_project)), m_manifest(std::move(other.m_manifest)),
      m_shader_materials(std::move(other.m_shader_materials)),
      m_resources(std::move(other.m_resources)),
      m_prepared_media(std::move(other.m_prepared_media)),
      m_placeholder_videos(std::move(other.m_placeholder_videos)),
      m_allow_deferred_videos(other.m_allow_deferred_videos)
{
    rebind_registries();
}

LoadedCompiledPackage& LoadedCompiledPackage::operator=(LoadedCompiledPackage&& other) noexcept
{
    if (this != &other) {
        m_project = std::move(other.m_project);
        m_manifest = std::move(other.m_manifest);
        m_shader_materials = std::move(other.m_shader_materials);
        m_resources = std::move(other.m_resources);
        m_prepared_media = std::move(other.m_prepared_media);
        m_placeholder_videos = std::move(other.m_placeholder_videos);
        m_allow_deferred_videos = other.m_allow_deferred_videos;
        rebind_registries();
    }
    return *this;
}

const PlaceholderVideo*
LoadedCompiledPackage::find_placeholder_video(const AssetId& id) const noexcept
{
    for (const auto& placeholder : m_placeholder_videos)
        if (placeholder.asset == id)
            return &placeholder;
    return nullptr;
}

Result<void, Diagnostics>
LoadedCompiledPackage::install_placeholder_video(PlaceholderVideo placeholder)
{
    Diagnostics diagnostics;
    if (!m_allow_deferred_videos) {
        add_assembly_error(diagnostics, "runtime_package.placeholder_video_disallowed",
                           "Placeholder video simulation is only permitted in editor Play.",
                           "/placeholder_videos");
        return Result<void, Diagnostics>::failure(std::move(diagnostics));
    }
    const auto* asset = m_project.find_asset(placeholder.asset);
    if (!asset || asset->kind != compiled::AssetKind::Video) {
        add_assembly_error(diagnostics, "runtime_package.invalid_placeholder_video",
                           "Placeholder simulation must match a declared Video Asset.",
                           "/placeholder_videos");
        return Result<void, Diagnostics>::failure(std::move(diagnostics));
    }
    if (m_prepared_media.find_video(placeholder.asset) != nullptr) {
        add_assembly_error(diagnostics, "runtime_package.placeholder_video_already_ready",
                           "Cannot simulate Video Asset '" + placeholder.asset.text() +
                               "' because prepared media is already available.",
                           "/placeholder_videos");
        return Result<void, Diagnostics>::failure(std::move(diagnostics));
    }
    if (placeholder.width == 0 || placeholder.height == 0 || placeholder.width > 8192 ||
        placeholder.height > 8192 || placeholder.samples.empty() ||
        placeholder.samples.size() > 65536) {
        add_assembly_error(diagnostics, "runtime_package.invalid_placeholder_video",
                           "Placeholder video requires verified dimensions and non-empty samples.",
                           "/placeholder_videos");
        return Result<void, Diagnostics>::failure(std::move(diagnostics));
    }
    const auto computed_duration = placeholder_video_duration_ms(placeholder);
    if (!computed_duration || *computed_duration != placeholder.duration_ms) {
        add_assembly_error(diagnostics, "runtime_package.invalid_placeholder_timing",
                           "Placeholder video duration must match the sum of verified sample "
                           "durations.",
                           "/placeholder_videos");
        return Result<void, Diagnostics>::failure(std::move(diagnostics));
    }
    for (const auto& marker : asset->markers) {
        if (marker.time_ms > placeholder.duration_ms) {
            add_assembly_error(diagnostics, "runtime_package.invalid_placeholder_markers",
                               "Playback Marker '" + marker.id + "' (" +
                                   std::to_string(marker.time_ms) +
                                   " ms) exceeds verified duration (" +
                                   std::to_string(placeholder.duration_ms) + " ms).",
                               "/placeholder_videos");
            return Result<void, Diagnostics>::failure(std::move(diagnostics));
        }
    }
    for (const auto& override_entry : asset->marker_overrides) {
        for (const auto& marker : override_entry.markers) {
            if (marker.time_ms > placeholder.duration_ms) {
                add_assembly_error(diagnostics, "runtime_package.invalid_placeholder_markers",
                                   "Localized Playback Marker '" + marker.id + "' for '" +
                                       override_entry.locale + "' exceeds verified duration (" +
                                       std::to_string(placeholder.duration_ms) + " ms).",
                                   "/placeholder_videos");
                return Result<void, Diagnostics>::failure(std::move(diagnostics));
            }
        }
    }
    for (const auto& animation : m_project.animations()) {
        for (const auto& motion : animation.motions) {
            if (motion.kind != compiled::AnimationMotionKind::Video || !motion.video)
                continue;
            const auto* resolved =
                m_project.resolve_asset(*motion.video, m_project.localization().default_locale);
            const AssetId physical = resolved ? resolved->id : *motion.video;
            if (physical != placeholder.asset && *motion.video != placeholder.asset)
                continue;
            if (motion.source_range && motion.source_range->end_ms > placeholder.duration_ms) {
                add_assembly_error(diagnostics, "runtime_package.invalid_placeholder_trim",
                                   "Animation motion '" + animation.id.text() + "/" +
                                       motion.id.text() + "' trim end (" +
                                       std::to_string(motion.source_range->end_ms) +
                                       " ms) exceeds verified duration (" +
                                       std::to_string(placeholder.duration_ms) + " ms).",
                                   "/placeholder_videos");
                return Result<void, Diagnostics>::failure(std::move(diagnostics));
            }
        }
    }
    const auto existing = std::ranges::find_if(
        m_placeholder_videos, [&](const auto& entry) { return entry.asset == placeholder.asset; });
    if (existing != m_placeholder_videos.end())
        *existing = std::move(placeholder);
    else
        m_placeholder_videos.push_back(std::move(placeholder));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> LoadedCompiledPackage::install_prepared_video(PreparedVideo video)
{
    Diagnostics diagnostics;
    if (!m_allow_deferred_videos) {
        add_assembly_error(diagnostics, "runtime_package.deferred_video_disallowed",
                           "Hot-installing prepared video is only permitted in editor Play.",
                           "/prepared_media");
        return Result<void, Diagnostics>::failure(std::move(diagnostics));
    }
    const auto* asset = m_project.find_asset(video.asset);
    if (!asset || asset->kind != compiled::AssetKind::Video) {
        add_assembly_error(diagnostics, "runtime_package.invalid_prepared_video",
                           "Prepared media must match a declared Video Asset.", "/prepared_media");
        return Result<void, Diagnostics>::failure(std::move(diagnostics));
    }
    const bool valid_hash = is_valid_sha256(video.content_hash);
    const auto expected_video_path =
        valid_hash ? ("assets/.prepared-media/" + video.content_hash + "/opaque.webm")
                   : std::string{};
    if (!valid_hash || !ProjectPackageWriter::is_allowed_package_path(video.browser_video.path) ||
        video.browser_video.path != expected_video_path || video.browser_video.width == 0 ||
        video.browser_video.height == 0 || video.browser_video.width > 8192 ||
        video.browser_video.height > 8192 || video.samples.empty() ||
        std::ranges::any_of(video.samples,
                            [](const auto& sample) { return sample.duration_ms == 0; })) {
        add_assembly_error(diagnostics, "runtime_package.invalid_browser_video",
                           "Installed prepared video failed decoder and content validation.",
                           "/prepared_media");
        return Result<void, Diagnostics>::failure(std::move(diagnostics));
    }
    if (video.alpha_webp) {
        const auto& alpha = *video.alpha_webp;
        const bool valid_alpha_hash = is_valid_sha256(alpha.content_hash);
        const auto expected_alpha_path =
            valid_alpha_hash ? ("assets/.prepared-media/" + alpha.content_hash + "/alpha.webp")
                             : std::string{};
        if (!valid_alpha_hash || !ProjectPackageWriter::is_allowed_package_path(alpha.path) ||
            alpha.path != expected_alpha_path || alpha.width != video.browser_video.width ||
            alpha.height != video.browser_video.height) {
            add_assembly_error(diagnostics, "runtime_package.invalid_video_alpha",
                               "Installed prepared video alpha failed validation.",
                               "/prepared_media");
            return Result<void, Diagnostics>::failure(std::move(diagnostics));
        }
    }
    if (video.mask_alpha_webp) {
        const auto& mask = *video.mask_alpha_webp;
        const bool valid_mask_hash = is_valid_sha256(mask.content_hash);
        const auto expected_mask_path =
            valid_mask_hash ? ("assets/.prepared-media/" + mask.content_hash + "/alpha.webp")
                            : std::string{};
        if (!valid_mask_hash || !ProjectPackageWriter::is_allowed_package_path(mask.path) ||
            mask.path != expected_mask_path || mask.width != video.browser_video.width ||
            mask.height != video.browser_video.height) {
            add_assembly_error(diagnostics, "runtime_package.invalid_video_alpha",
                               "Installed prepared video mask alpha failed validation.",
                               "/prepared_media");
            return Result<void, Diagnostics>::failure(std::move(diagnostics));
        }
    }
    if (video.cinematic_audio) {
        const auto& audio = *video.cinematic_audio;
        const bool valid_audio_hash = is_valid_sha256(audio.content_hash);
        const auto expected_audio_path =
            valid_audio_hash ? ("assets/.prepared-media/" + audio.content_hash + "/audio.flac")
                             : std::string{};
        if (!valid_audio_hash || !ProjectPackageWriter::is_allowed_package_path(audio.path) ||
            audio.path != expected_audio_path || audio.duration_ms == 0) {
            add_assembly_error(diagnostics, "runtime_package.invalid_cinematic_audio",
                               "Installed prepared cinematic audio failed validation.",
                               "/prepared_media");
            return Result<void, Diagnostics>::failure(std::move(diagnostics));
        }
    }
    const auto ensure_entry = [&](const std::string& path) {
        if (std::ranges::none_of(m_manifest.entries,
                                 [&](const auto& entry) { return entry.path == path; })) {
            m_manifest.entries.push_back({path, 0, std::nullopt});
        }
    };
    for (const auto& path : video.file_paths())
        ensure_entry(path);
    std::erase_if(m_placeholder_videos,
                  [&](const auto& entry) { return entry.asset == video.asset; });
    const auto existing = std::ranges::find_if(
        m_prepared_media.videos, [&](const auto& entry) { return entry.asset == video.asset; });
    if (existing != m_prepared_media.videos.end())
        *existing = std::move(video);
    else
        m_prepared_media.videos.push_back(std::move(video));
    return Result<void, Diagnostics>::success();
}

void LoadedCompiledPackage::rebind_registries() noexcept
{
    m_resources.project = &m_project;
    m_resources.shader_materials = m_shader_materials ? &*m_shader_materials : nullptr;
}

Result<LoadedCompiledPackage, Diagnostics> assemble_compiled_package(
    CompiledProject project, RuntimePackageManifest manifest,
    std::optional<ShaderMaterialProject> shader_materials, std::vector<RuntimePackageFile> files,
    PreparedMediaCatalog prepared_media, AssembleCompiledPackageOptions options)
{
    Diagnostics diagnostics;
    std::unordered_map<std::string, const RuntimePackageEntry*> declared;
    for (const auto& entry : manifest.entries)
        declared.emplace(entry.path, &entry);
    if (!declared.contains("game"))
        add_assembly_error(diagnostics, "runtime_package.missing_game",
                           "Package manifest must contain the compiled gameplay entry 'game'.",
                           "/entries");
    if (manifest.project.name != project.identity().name ||
        manifest.project.version != project.identity().version)
        add_assembly_error(diagnostics, "runtime_package.identity_mismatch",
                           "Package and gameplay project identities do not match.", "/project");
    const auto& settings = project.settings();
    if (!manifest.display) {
        add_assembly_error(diagnostics, "runtime_package.display_missing",
                           "Package manifest must publish compiled display settings.", "/display");
    } else if (manifest.display->reference_resolution.width !=
                   settings.display.reference_resolution.width ||
               manifest.display->reference_resolution.height !=
                   settings.display.reference_resolution.height ||
               manifest.display->world_raster_policy != settings.display.world_raster_policy ||
               manifest.display->bar_color != settings.display.bar_color) {
        add_assembly_error(diagnostics, "runtime_package.display_mismatch",
                           "Package and gameplay display settings do not match.", "/display");
    }
    const auto same_scale_policy = [](const compiled::AccessibilityScalePolicy& left,
                                      const compiled::AccessibilityScalePolicy& right) {
        return left.enabled == right.enabled && left.minimum == right.minimum &&
               left.maximum == right.maximum;
    };
    if (!manifest.accessibility) {
        add_assembly_error(diagnostics, "runtime_package.accessibility_missing",
                           "Package manifest must publish compiled accessibility settings.",
                           "/accessibility");
    } else if (!same_scale_policy(manifest.accessibility->ui_scale,
                                  settings.accessibility.ui_scale) ||
               !same_scale_policy(manifest.accessibility->text_scale,
                                  settings.accessibility.text_scale)) {
        add_assembly_error(diagnostics, "runtime_package.accessibility_mismatch",
                           "Package and gameplay accessibility settings do not match.",
                           "/accessibility");
    }

    std::unordered_map<std::string, const RuntimePackageFile*> actual;
    for (std::size_t index = 0; index < files.size(); ++index) {
        const auto& file = files[index];
        if (file.path != "manifest.json" &&
            !ProjectPackageWriter::is_allowed_package_path(file.path))
            add_assembly_error(
                diagnostics, "runtime_package.invalid_path",
                "Actual package entry path is unsafe or outside the runtime package layout.",
                "/files/" + std::to_string(index) + "/path");
        if (!actual.emplace(file.path, &file).second)
            add_assembly_error(diagnostics, "runtime_package.duplicate_entry",
                               "Actual package contains duplicate entry '" + file.path + "'.",
                               "/files/" + std::to_string(index) + "/path");
    }
    for (const auto& entry : manifest.entries) {
        const auto found = actual.find(entry.path);
        if (found == actual.end()) {
            add_assembly_error(diagnostics, "runtime_package.missing_entry",
                               "Declared package entry '" + entry.path + "' is missing.",
                               "/entries");
            continue;
        }
        if (found->second->size != entry.size)
            add_assembly_error(
                diagnostics, "runtime_package.size_mismatch",
                "Package entry size does not match manifest for '" + entry.path + "'.", "/entries");
        if (entry.checksum && found->second->checksum != entry.checksum)
            add_assembly_error(diagnostics, "runtime_package.checksum_mismatch",
                               "Package entry checksum does not match manifest for '" + entry.path +
                                   "'.",
                               "/checksums");
    }
    for (const auto& [path, file] : actual)
        if (!declared.contains(path) && path != "manifest.json")
            add_assembly_error(diagnostics, "runtime_package.undeclared_entry",
                               "Package contains undeclared entry '" + path + "'.", "/files");

    PreparedResourceRegistries registries;
    index_collection(registries.asset_indexes, project.assets(),
                     [](const auto& asset) { return asset.id; });
    index_collection(registries.layout_indexes, project.layouts(),
                     [](const auto& layout) { return layout.id; });
    index_collection(registries.script_indexes, project.scripts(),
                     [](const auto& script) { return script.id; });
    for (std::size_t locale_index = 0; locale_index < project.localization().locales.size();
         ++locale_index) {
        const auto& locale = project.localization().locales[locale_index];
        if (!locale.catalog_path)
            continue;
        const auto path = normalized_package_path(*locale.catalog_path);
        if (!ProjectPackageWriter::is_allowed_package_path(path) ||
            !path.starts_with("localization/"))
            add_assembly_error(diagnostics, "runtime_package.invalid_locale_catalog_path",
                               "Locale catalog path is unsafe or outside localization/.",
                               "/localization/locales/" + std::to_string(locale_index) +
                                   "/catalogPath");
        else if (!declared.contains(path))
            add_assembly_error(diagnostics, "runtime_package.missing_locale_catalog",
                               "Locale catalog package entry is missing: '" + path + "'.",
                               "/localization/locales/" + std::to_string(locale_index) +
                                   "/catalogPath");
    }

    for (std::size_t asset_index = 0; asset_index < project.assets().size(); ++asset_index) {
        const auto& asset = project.assets()[asset_index];
        const std::string path = normalized_package_path(asset.path);
        if (!ProjectPackageWriter::is_allowed_package_path(path))
            add_assembly_error(
                diagnostics, "runtime_package.invalid_asset_path",
                "Gameplay asset path is unsafe or outside the runtime package layout for asset '" +
                    asset.id.text() + "'.",
                "/resources/assets");
        else if (asset.kind == compiled::AssetKind::Video) {
            if (declared.contains(path))
                add_assembly_error(diagnostics, "runtime_package.unexpected_video_source",
                                   "Source Video must not be distributed: " + path,
                                   "/resources/assets");
        } else {
            // Runtime localization may omit the authored base bytes only when every selectable
            // packaged locale resolves this logical Asset to a different physical realization.
            const bool source_path_required =
                manifest.kind != RuntimePackageKind::Runtime || asset.localized.empty() ||
                std::ranges::any_of(project.localization().locales,
                                    [&](const compiled::LocaleDefinition& locale) {
                                        return locale.supported &&
                                               project.resolve_asset(asset.id, locale.locale) ==
                                                   &asset;
                                    }) ||
                (asset.kind == compiled::AssetKind::Audio &&
                 std::ranges::any_of(
                     project.localization().audio_locales, [&](const std::string& locale) {
                         return project.find_asset_realization(asset.id, locale) == &asset;
                     }));
            if (asset.kind == compiled::AssetKind::Audio) {
                const auto speech_path = prepared_speech_path(asset.id.text());
                if (asset.speech_timing != declared.contains(speech_path) ||
                    (asset.speech_timing && prepared_speech_path_for_audio(path) != speech_path))
                    add_assembly_error(diagnostics, "runtime_package.invalid_speech_timing",
                                       "Speech timing does not match Audio Asset '" +
                                           asset.id.text() + "'.",
                                       "/resources/assets");
            }
            if (source_path_required && !declared.contains(path))
                add_assembly_error(diagnostics, "runtime_package.missing_asset",
                                   "Gameplay asset '" + asset.id.text() +
                                       "' is missing package entry '" + path + "'.",
                                   "/resources/assets");
        }
        for (const auto& alias : asset.aliases) {
            if (alias.empty() || !registries.asset_aliases.emplace(alias, asset_index).second)
                add_assembly_error(diagnostics, "runtime_package.duplicate_asset_alias",
                                   "Asset alias is empty or duplicated: '" + alias + "'.",
                                   "/resources/assets");
        }
    }

    std::unordered_set<AssetId> required_videos;
    std::unordered_set<AssetId> cinematic_videos;
    std::unordered_set<AssetId> stage_audio_videos;
    const auto add_video_realizations = [&](const AssetId& logical, bool cinematic,
                                            bool stage_audio = false) {
        bool selected = false;
        for (const auto& locale : project.localization().locales) {
            if (!locale.supported)
                continue;
            selected = true;
            const auto* resolved = project.resolve_asset(logical, locale.locale);
            const auto& physical = resolved ? resolved->id : logical;
            required_videos.insert(physical);
            if (cinematic)
                cinematic_videos.insert(physical);
            if (stage_audio)
                stage_audio_videos.insert(physical);
        }
        if (!selected) {
            required_videos.insert(logical);
            if (cinematic)
                cinematic_videos.insert(logical);
            if (stage_audio)
                stage_audio_videos.insert(logical);
        }
    };
    for (const auto& animation : project.animations()) {
        for (const auto& motion : animation.motions) {
            if (!motion.video)
                continue;
            add_video_realizations(*motion.video, false);
        }
    }
    for (const auto& scene : project.scenes()) {
        for (const auto& instruction : scene.program.instructions) {
            if (const auto* play_video =
                    std::get_if<compiled::PlayVideoInstruction>(&instruction)) {
                add_video_realizations(play_video->video,
                                       play_video->audio_source ==
                                           compiled::CinematicAudioSource::Embedded);
            }
        }
    }
    for (const auto& asset : project.assets()) {
        if (asset.kind == compiled::AssetKind::Video && asset.cinematic)
            add_video_realizations(asset.id, true);
        if (asset.kind == compiled::AssetKind::Video &&
            (asset.direct_video || asset.stage_video_audio))
            add_video_realizations(asset.id, false, asset.stage_video_audio);
    }
    std::unordered_set<std::string> media_paths;
    std::unordered_set<AssetId> prepared_video_assets;
    for (std::size_t index = 0; index < prepared_media.videos.size(); ++index) {
        const auto& prepared = prepared_media.videos[index];
        const auto pointer = "/prepared_media/videos/" + std::to_string(index);
        if (!required_videos.contains(prepared.asset))
            add_assembly_error(diagnostics, "runtime_package.unexpected_prepared_video",
                               "Unselected Video Asset: " + prepared.asset.text(), pointer);
        for (auto& path : prepared.file_paths())
            media_paths.insert(std::move(path));
        if (!prepared_video_assets.insert(prepared.asset).second)
            add_assembly_error(diagnostics, "runtime_package.duplicate_prepared_video",
                               "Prepared media contains a duplicate Video Asset entry.", pointer);
        const auto* asset = project.find_asset(prepared.asset);
        if (!asset || asset->kind != compiled::AssetKind::Video)
            add_assembly_error(diagnostics, "runtime_package.invalid_prepared_video",
                               "Prepared media must match a declared Video Asset.", pointer);
        const bool valid_hash = is_valid_sha256(prepared.content_hash);
        const auto expected_video_path =
            valid_hash ? ("assets/.prepared-media/" + prepared.content_hash + "/opaque.webm")
                       : std::string{};
        const auto& browser = prepared.browser_video;
        if (!valid_hash || !ProjectPackageWriter::is_allowed_package_path(browser.path) ||
            browser.path != expected_video_path || !declared.contains(browser.path) ||
            browser.width == 0 || browser.height == 0 || browser.width > 8192 ||
            browser.height > 8192)
            add_assembly_error(
                diagnostics, "runtime_package.invalid_browser_video",
                "Prepared browser video must match decoder bounds and package inventory.", pointer);
        if (prepared.alpha_webp) {
            const auto& alpha = *prepared.alpha_webp;
            const bool valid_alpha_hash = is_valid_sha256(alpha.content_hash);
            const auto expected_alpha_path =
                valid_alpha_hash ? ("assets/.prepared-media/" + alpha.content_hash + "/alpha.webp")
                                 : std::string{};
            const bool safe = valid_alpha_hash &&
                              ProjectPackageWriter::is_allowed_package_path(alpha.path) &&
                              alpha.path == expected_alpha_path;
            const bool dims_ok = alpha.width > 0 && alpha.height > 0 && alpha.width <= 8192 &&
                                 alpha.height <= 8192 && alpha.width == browser.width &&
                                 alpha.height == browser.height;
            if (!safe || !declared.contains(alpha.path) || !dims_ok)
                add_assembly_error(
                    diagnostics, "runtime_package.invalid_video_alpha",
                    "Prepared video alpha must be a content-addressed private WebP in the package "
                    "inventory matching the video dimensions (path=" +
                        alpha.path + ", validPath=" + (safe ? "yes" : "no") +
                        ", declared=" + (declared.contains(alpha.path) ? "yes" : "no") + ").",
                    pointer);
        }
        if (prepared.mask_alpha_webp) {
            const auto& mask = *prepared.mask_alpha_webp;
            const bool valid_mask_hash = is_valid_sha256(mask.content_hash);
            const auto expected_mask_path =
                valid_mask_hash ? ("assets/.prepared-media/" + mask.content_hash + "/alpha.webp")
                                : std::string{};
            const bool safe = valid_mask_hash &&
                              ProjectPackageWriter::is_allowed_package_path(mask.path) &&
                              mask.path == expected_mask_path;
            const bool dims_ok = mask.width > 0 && mask.height > 0 && mask.width <= 8192 &&
                                 mask.height <= 8192 && mask.width == browser.width &&
                                 mask.height == browser.height;
            if (!safe || !declared.contains(mask.path) || !dims_ok)
                add_assembly_error(
                    diagnostics, "runtime_package.invalid_video_alpha",
                    "Prepared video mask alpha must be a content-addressed private WebP in the "
                    "package inventory matching the video dimensions.",
                    pointer);
        }
        if (stage_audio_videos.contains(prepared.asset) && !prepared.cinematic_audio &&
            !prepared.no_source_audio)
            add_assembly_error(diagnostics, "runtime_package.missing_video_soundtrack",
                               "Video Asset '" + prepared.asset.text() +
                                   "' plays its soundtrack on a Stage, but its prepared media "
                                   "neither has one nor says that the source is silent.",
                               pointer + "/cinematicAudio");
        if (prepared.cinematic_audio) {
            if (!cinematic_videos.contains(prepared.asset) &&
                !stage_audio_videos.contains(prepared.asset)) {
                add_assembly_error(diagnostics, "runtime_package.unexpected_cinematic_audio",
                                   "Silent-only Video Asset '" + prepared.asset.text() +
                                       "' must not ship extracted cinematic audio.",
                                   pointer + "/cinematicAudio");
            } else {
                const auto& audio = *prepared.cinematic_audio;
                const bool valid_audio_hash = is_valid_sha256(audio.content_hash);
                const auto expected_audio_path =
                    valid_audio_hash
                        ? ("assets/.prepared-media/" + audio.content_hash + "/audio.flac")
                        : std::string{};
                const bool safe = valid_audio_hash &&
                                  ProjectPackageWriter::is_allowed_package_path(audio.path) &&
                                  audio.path == expected_audio_path;
                if (!safe || !declared.contains(audio.path) || audio.duration_ms == 0)
                    add_assembly_error(
                        diagnostics, "runtime_package.invalid_cinematic_audio",
                        "Prepared cinematic audio must be a content-addressed private FLAC in the "
                        "package inventory with positive duration.",
                        pointer + "/cinematicAudio");
            }
        }
        if (!prepared.cinematic_subtitles.empty()) {
            if (!cinematic_videos.contains(prepared.asset)) {
                add_assembly_error(diagnostics, "runtime_package.unexpected_cinematic_subtitles",
                                   "Silent-only Video Asset '" + prepared.asset.text() +
                                       "' must not ship cinematic subtitle tracks.",
                                   pointer + "/cinematicSubtitles");
            } else {
                std::unordered_set<std::string> seen_locales;
                for (std::size_t sub_index = 0; sub_index < prepared.cinematic_subtitles.size();
                     ++sub_index) {
                    const auto& sub = prepared.cinematic_subtitles[sub_index];
                    const auto sp = pointer + "/cinematicSubtitles/" + std::to_string(sub_index);
                    if (sub.locale.empty() || !seen_locales.insert(sub.locale).second)
                        add_assembly_error(
                            diagnostics, "runtime_package.duplicate_subtitle_locale",
                            "Cinematic subtitle locale must be non-empty and unique.",
                            sp + "/locale");
                    const bool valid_sub_hash = is_valid_sha256(sub.content_hash);
                    const auto expected_sub_path =
                        valid_sub_hash
                            ? ("assets/.prepared-media/" + sub.content_hash + "/subtitles.json")
                            : std::string{};
                    const bool safe = valid_sub_hash &&
                                      ProjectPackageWriter::is_allowed_package_path(sub.path) &&
                                      sub.path == expected_sub_path;
                    if (!safe || !declared.contains(sub.path))
                        add_assembly_error(
                            diagnostics, "runtime_package.invalid_cinematic_subtitle",
                            "Prepared cinematic subtitle must be a content-addressed private JSON "
                            "in the package inventory.",
                            sp);
                }
            }
        }
        if (asset && asset->kind == compiled::AssetKind::Video &&
            cinematic_videos.contains(prepared.asset)) {
            for (const auto& declared_sub : asset->subtitles) {
                if (!prepared.find_subtitle(declared_sub.locale))
                    add_assembly_error(diagnostics, "runtime_package.missing_cinematic_subtitle",
                                       "Cinematic Video Asset '" + prepared.asset.text() +
                                           "' is missing prepared subtitle track for locale '" +
                                           declared_sub.locale + "'.",
                                       pointer + "/cinematicSubtitles");
            }
        }
        if (prepared.samples.empty())
            add_assembly_error(diagnostics, "runtime_package.empty_prepared_video",
                               "Prepared video must contain at least one timed sample.", pointer);
        for (std::size_t sample_index = 0; sample_index < prepared.samples.size(); ++sample_index) {
            if (prepared.samples[sample_index].duration_ms == 0)
                add_assembly_error(diagnostics,
                                   "runtime_package.invalid_prepared_video_sample_duration",
                                   "Prepared video sample duration must be positive.",
                                   pointer + "/samples/" + std::to_string(sample_index));
        }
    }
    if (!options.allow_deferred_videos) {
        for (const auto& id : required_videos)
            if (!prepared_video_assets.contains(id))
                add_assembly_error(diagnostics, "runtime_package.missing_prepared_video",
                                   "Video Asset '" + id.text() +
                                       "' has no prepared runtime representation.",
                                   "/resources/animations");
    }
    for (const auto& entry : manifest.entries)
        if (entry.path.starts_with("assets/.prepared-media/") &&
            entry.path != "assets/.prepared-media/manifest.json" &&
            !media_paths.contains(entry.path))
            add_assembly_error(diagnostics, "runtime_package.unexpected_media_file",
                               "Unreferenced prepared media: " + entry.path, "/entries");

    if (manifest.shader_materials.has_value() != shader_materials.has_value())
        add_assembly_error(diagnostics, "runtime_package.shader_manifest_mismatch",
                           "Package shader/material declaration and decoded document must both be "
                           "present or absent.",
                           "/shader_materials");
    if (manifest.shader_materials && !declared.contains(manifest.shader_materials->entry))
        add_assembly_error(diagnostics, "runtime_package.missing_shader_manifest",
                           "Declared shader/material document is missing from package entries.",
                           "/shader_materials/entry");
    if (manifest.kind == RuntimePackageKind::Runtime && manifest.shader_materials &&
        !manifest.shader_materials->sources_stripped)
        add_assembly_error(diagnostics, "runtime_package.runtime_shader_sources",
                           "Runtime packages must declare stripped shader sources.",
                           "/shader_materials/sources_stripped");

    if (shader_materials) {
        for (std::size_t index = 0; index < shader_materials->materials.size(); ++index) {
            const auto& material = shader_materials->materials[index];
            if (!registries.material_indexes.emplace(material.id.string(), index).second)
                add_assembly_error(diagnostics, "runtime_package.duplicate_material",
                                   "Duplicate material ID '" + material.id.string() + "'.",
                                   "/materials");
        }
        std::unordered_set<std::string> shader_ids;
        for (const auto& shader : shader_materials->shaders) {
            if (manifest.shader_materials && manifest.shader_materials->sources_stripped) {
                for (const auto& stage : shader.stages) {
                    if (!stage.source.empty() || !stage.source_text.empty())
                        add_assembly_error(
                            diagnostics, "runtime_package.unstripped_shader_source",
                            "Shader source remains although the manifest declares it stripped.",
                            "/shaders");
                }
            }
            if (!shader_ids.insert(shader.id.string()).second)
                add_assembly_error(diagnostics, "runtime_package.duplicate_shader",
                                   "Duplicate shader ID '" + shader.id.string() + "'.", "/shaders");
            for (const auto& binding : shader.role_bindings) {
                if ((binding.vertex_shader &&
                     !find_shader(*shader_materials, *binding.vertex_shader)) ||
                    (binding.fragment_shader &&
                     !find_shader(*shader_materials, *binding.fragment_shader)))
                    add_assembly_error(diagnostics, "runtime_package.unknown_shader_binding",
                                       "Shader role binding references an unknown shader.",
                                       "/shaders");
            }
            for (const auto& stage : shader.stages) {
                for (const auto& binary : stage.compiled) {
                    if (binary.path.starts_with("system:/"))
                        continue;
                    if (std::find(manifest.shader_variants.begin(), manifest.shader_variants.end(),
                                  binary.variant) == manifest.shader_variants.end())
                        add_assembly_error(diagnostics, "runtime_package.undeclared_shader_variant",
                                           "Compiled shader variant '" + binary.variant +
                                               "' is not declared by the package.",
                                           "/shader_variants");
                    const std::string path = normalized_package_path(binary.path);
                    if (!ProjectPackageWriter::is_allowed_package_path(path) ||
                        !declared.contains(path))
                        add_assembly_error(diagnostics, "runtime_package.missing_shader_binary",
                                           "Compiled shader binary is missing or unsafe: '" + path +
                                               "'.",
                                           "/shaders");
                }
            }
        }
        for (const auto& material : shader_materials->materials) {
            for (const auto& variant : manifest.shader_variants) {
                const auto resolution =
                    resolve_material_shader_program(*shader_materials, material.id, variant);
                if (!resolution.ok())
                    add_assembly_error(diagnostics, "runtime_package.incomplete_material_variant",
                                       "Material '" + material.id.string() +
                                           "' cannot resolve compiled shader variant '" + variant +
                                           "'.",
                                       "/materials");
            }
        }
    }
    const ShaderMaterialProject empty_shader_materials;
    validate_localized_active_text(
        project, shader_materials ? *shader_materials : empty_shader_materials, diagnostics);

    std::unordered_set<std::string> required_materials;
    collect_material_ids(project, required_materials);
    std::unordered_set<std::string> hotspot_materials;
    collect_hotspot_material_ids(project, hotspot_materials);
    required_materials.insert(hotspot_materials.begin(), hotspot_materials.end());
    for (const auto& material : required_materials) {
        if (!registries.material_indexes.contains(material))
            add_assembly_error(diagnostics, "runtime_package.missing_gameplay_material",
                               "Gameplay references missing material '" + material + "'.",
                               "/materials");
    }
    if (const auto* spatial = project.spatial())
        for (const auto& [id, stage] : spatial->stages)
            for (const auto& output : stage.outputs)
                for (const auto& pass : output.postprocess) {
                    const auto* material =
                        shader_materials ? find_material(*shader_materials,
                                                         noveltea::MaterialId(pass.material.text()))
                                         : nullptr;
                    if (!material || material->role != ShaderRole::Postprocess) {
                        add_assembly_error(
                            diagnostics, "runtime_package.stage_postprocess_material",
                            "Stage '" + id.text() + "' requires postprocess Material '" +
                                pass.material.text() + "'.",
                            "/materials");
                        continue;
                    }
                    for (const auto& variant : manifest.shader_variants) {
                        const auto resolved = resolve_material_shader_program(
                            *shader_materials, material->id, variant);
                        if (!resolved.program)
                            continue;
                        for (const auto& texture : pass.textures)
                            if (std::ranges::none_of(resolved.program->samplers,
                                                     [&](const auto& sampler) {
                                                         return sampler.name == texture.name;
                                                     }))
                                add_assembly_error(
                                    diagnostics, "runtime_package.stage_postprocess_sampler",
                                    "Stage output postprocess names unknown sampler '" +
                                        texture.name + "'.",
                                    "/materials");
                    }
                }
    if (shader_materials) {
        for (const auto& material : hotspot_materials) {
            const auto found = registries.material_indexes.find(material);
            if (found == registries.material_indexes.end())
                continue;
            const auto& definition = shader_materials->materials[found->second];
            if (definition.role != ShaderRole::HotspotOverlay) {
                add_assembly_error(diagnostics, "runtime_package.invalid_hotspot_material_role",
                                   "Hotspot highlight material '" + material +
                                       "' must use the hotspot-overlay role.",
                                   "/materials");
                continue;
            }
        }
        const auto validate_region_highlight = [&](const InputRegion& region) {
            if (!region.has_highlight())
                return;
            const auto* highlight =
                std::get_if<compiled::MaterialHotspotHighlight>(&region.highlight);
            if (!highlight)
                return;
            const auto* material =
                find_material(*shader_materials, noveltea::MaterialId(highlight->material.text()));
            const auto* shader =
                material ? find_shader(*shader_materials, material->shader) : nullptr;
            if (!shader || std::ranges::none_of(shader->samplers, [](const auto& sampler) {
                    return sampler.name == "s_hotspotMask" && sampler.stage == 1 &&
                           sampler.binding == ShaderSamplerSemantic::EngineHotspotMask;
                }))
                add_assembly_error(
                    diagnostics, "runtime_package.region_highlight_mask_sampler_missing",
                    "Region highlight Material must declare the stage-1 mask sampler.",
                    "/materials");
        };
        const auto validate_interactable_regions =
            [&](const compiled::InteractableDefinition& definition) {
                for (const auto& region : definition.presentation.input_regions)
                    validate_region_highlight(
                        lower_interactable_input_region(region, {0, 0, 1, 1}, false));
            };
        for (const auto& definition : project.interactables())
            validate_interactable_regions(definition);
        for (const auto& archetype : project.archetypes())
            if (const auto* definition =
                    std::get_if<compiled::InteractableDefinition>(&archetype.configuration))
                validate_interactable_regions(*definition);
        if (const auto* spatial = project.spatial()) {
            const auto nodes = [&](const auto& self, const std::vector<StageNode>& values) -> void {
                for (const auto& node : values) {
                    for (const auto& attachment : node.attachments)
                        if (const auto* region = std::get_if<InputRegion>(&attachment))
                            validate_region_highlight(*region);
                    self(self, node.children);
                }
            };
            for (const auto& [_, stage] : spatial->stages)
                nodes(nodes, stage.nodes);
            for (const auto& [_, composition] : spatial->compositions)
                nodes(nodes, composition.nodes);
        }
    }

    if (!diagnostics.empty())
        return Result<LoadedCompiledPackage, Diagnostics>::failure(std::move(diagnostics));
    return Result<LoadedCompiledPackage, Diagnostics>::success(LoadedCompiledPackage(
        std::move(project), std::move(manifest), std::move(shader_materials), std::move(registries),
        std::move(prepared_media), options.allow_deferred_videos));
}

std::optional<ResolvedPreparedVideoMotion> resolve_prepared_video_motion(
    const PreparedVideo& video,
    const std::optional<compiled::VideoAnimationSourceRange>& source_range,
    const std::optional<compiled::VideoFrameSampling>& frame_sampling)
{
    const auto source_duration = prepared_video_duration_ms(video);
    if (!source_duration || video.samples.empty())
        return std::nullopt;
    std::vector<std::uint64_t> source_starts;
    source_starts.reserve(video.samples.size());
    std::uint64_t cursor = 0;
    for (const auto& sample : video.samples) {
        source_starts.push_back(cursor);
        cursor += sample.duration_ms;
    }
    std::size_t first = 0;
    std::size_t end = video.samples.size();
    std::uint64_t range_start = 0;
    std::uint64_t logical_endpoint = *source_duration;
    if (source_range) {
        if (source_range->end_ms <= source_range->start_ms)
            return std::nullopt;
        range_start = source_range->start_ms;
        const std::uint64_t range_end = source_range->end_ms;
        while (first + 1 < video.samples.size() && source_starts[first + 1] <= range_start)
            ++first;
        end = first + 1;
        while (end < video.samples.size() && source_starts[end] < range_end)
            ++end;
        logical_endpoint = range_end - range_start;
    }
    if (logical_endpoint == 0 || first >= end)
        return std::nullopt;

    ResolvedPreparedVideoMotion resolved{
        .content_hash = video.content_hash,
        .browser_video = video.browser_video,
        .alpha_webp = video.alpha_webp,
        .source_duration_ms = *source_duration,
        .frames = {},
    };
    const auto mode =
        frame_sampling ? frame_sampling->mode : compiled::VideoFrameSamplingMode::Source;
    if (mode == compiled::VideoFrameSamplingMode::Source) {
        resolved.frames.reserve(end - first);
        for (std::size_t s = first; s < end; ++s) {
            const std::uint64_t from = s == first ? 0 : (source_starts[s] - range_start);
            const std::uint64_t to =
                s + 1 < end ? (source_starts[s + 1] - range_start) : logical_endpoint;
            if (to <= from)
                return std::nullopt;
            resolved.frames.push_back(
                {to - from, s, source_starts[s], video.samples[s].duration_ms});
        }
    } else if (mode == compiled::VideoFrameSamplingMode::RetainPercent) {
        if (!frame_sampling->percent || *frame_sampling->percent < 1 ||
            *frame_sampling->percent > 100)
            return std::nullopt;
        const std::size_t count = end - first;
        const std::size_t kept = std::min<std::size_t>(
            count, std::max<std::size_t>(
                       1, static_cast<std::size_t>(std::llround(
                              static_cast<double>(count) * (*frame_sampling->percent) / 100.0))));
        std::vector<std::size_t> kept_indices;
        kept_indices.reserve(kept);
        if (kept == 1) {
            kept_indices.push_back(first);
        } else if (kept < count) {
            const std::size_t last = count - 1;
            const std::size_t intervals = kept - 1;
            for (std::size_t n = 0; n < count; ++n) {
                if (n == 0 || n == last || (n * intervals) / last > ((n - 1) * intervals) / last)
                    kept_indices.push_back(first + n);
            }
        } else {
            for (std::size_t s = first; s < end; ++s)
                kept_indices.push_back(s);
        }
        resolved.frames.reserve(kept_indices.size());
        for (std::size_t k = 0; k < kept_indices.size(); ++k) {
            const std::size_t s = kept_indices[k];
            const std::uint64_t from = k == 0 ? 0 : (source_starts[s] - range_start);
            const std::uint64_t to = k + 1 < kept_indices.size()
                                         ? (source_starts[kept_indices[k + 1]] - range_start)
                                         : logical_endpoint;
            if (to <= from)
                return std::nullopt;
            resolved.frames.push_back(
                {to - from, s, source_starts[s], video.samples[s].duration_ms});
        }
    } else if (mode == compiled::VideoFrameSamplingMode::TargetFps) {
        if (!frame_sampling->fps || frame_sampling->fps->numerator == 0 ||
            frame_sampling->fps->denominator == 0)
            return std::nullopt;
        const long double step_ms = 1000.0L *
                                    static_cast<long double>(frame_sampling->fps->denominator) /
                                    static_cast<long double>(frame_sampling->fps->numerator);
        if (!std::isfinite(step_ms) || step_ms <= 0.0L)
            return std::nullopt;
        std::vector<std::uint64_t> trimmed_starts;
        trimmed_starts.reserve(end - first);
        for (std::size_t s = first; s < end; ++s)
            trimmed_starts.push_back(s == first ? 0 : (source_starts[s] - range_start));
        std::size_t local = 0;
        for (std::uint64_t k = 0;; ++k) {
            const std::uint64_t from =
                static_cast<std::uint64_t>(std::llround(static_cast<long double>(k) * step_ms));
            if (k > 0 && from >= logical_endpoint)
                break;
            const std::uint64_t next_rounded =
                static_cast<std::uint64_t>(std::llround(static_cast<long double>(k + 1) * step_ms));
            const std::uint64_t to =
                next_rounded < logical_endpoint ? next_rounded : logical_endpoint;
            if (to <= from)
                continue;
            const long double cutoff = (static_cast<long double>(k) + 0.5L) * step_ms;
            while (local + 1 < trimmed_starts.size() &&
                   static_cast<long double>(trimmed_starts[local + 1]) < cutoff)
                ++local;
            const std::size_t s = first + local;
            resolved.frames.push_back(
                {to - from, s, source_starts[s], video.samples[s].duration_ms});
            if (resolved.frames.size() > 65536)
                return std::nullopt;
            if (to >= logical_endpoint)
                break;
        }
    } else {
        return std::nullopt;
    }
    return resolved.frames.empty() ? std::nullopt : std::optional{std::move(resolved)};
}

std::optional<ResolvedPreparedVideoMotion> resolve_placeholder_video_motion(
    const PlaceholderVideo& placeholder,
    const std::optional<compiled::VideoAnimationSourceRange>& source_range,
    const std::optional<compiled::VideoFrameSampling>& frame_sampling)
{
    const auto duration = placeholder_video_duration_ms(placeholder);
    if (!duration || (source_range && source_range->end_ms > *duration))
        return std::nullopt;
    PreparedVideo view{
        .asset = placeholder.asset,
        .content_hash = "placeholder:" + placeholder.asset.text(),
        .browser_video = {.path = {}, .width = placeholder.width, .height = placeholder.height},
        .samples = placeholder.samples,
    };
    auto resolved = resolve_prepared_video_motion(view, source_range, frame_sampling);
    if (resolved)
        resolved->is_placeholder = true;
    return resolved;
}

} // namespace noveltea::core
