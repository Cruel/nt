#include "host/focused_preview_presenter.hpp"
#include "noveltea/runtime_audio_adapter.hpp"
#include "noveltea/assets/prepared_video_texture.hpp"

#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/core/data_asset.hpp"
#include "noveltea/core/dialogue_cues.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/presentation/room_presentation.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/presentation/runtime_presentation_model.hpp"
#include "noveltea/runtime/runtime_capabilities.hpp"
#include "noveltea/runtime/runtime_executor.hpp"
#include "noveltea/runtime/runtime_world.hpp"
#include "noveltea/runtime/runtime_query_provider.hpp"
#include "noveltea/render/shader_manifest.hpp"
#include "noveltea/text/font.hpp"
#include "ui/rmlui/runtime_ui.hpp"
#include "stage_realizers.hpp"
#include "stage_simulation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>
#include <unordered_set>
#include <utility>

namespace noveltea::host {
namespace {

struct StaticRoomExecution {
    std::shared_ptr<const core::CompiledProject> project;
    presentation::RuntimePresentationModel model;
    std::unique_ptr<runtime::RuntimeExecutor> executor;
};

core::Diagnostic error(std::string code, std::string message, std::string pointer = {})
{
    return {
        .code = std::move(code), .message = std::move(message), .json_pointer = std::move(pointer)};
}

std::map<core::StageNodeKey, std::vector<core::StageControllerAttachment>>
focused_controller_attachments(const core::StageSnapshot& snapshot)
{
    std::map<core::StageNodeKey, std::vector<core::StageControllerAttachment>> result;
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            for (const auto& attachment : node.attachments)
                if (const auto* controller =
                        std::get_if<core::StageControllerAttachment>(&attachment))
                    result[node.key].push_back(*controller);
    return result;
}

// Mounted Layout documents are keyed by occurrence. They survive an in-place Stage update only
// while the same occurrences show the same Layouts. The definitions themselves are covered by the
// Stage resource signature.
bool same_layout_mounts(const core::StageSnapshot& left, const core::StageSnapshot& right)
{
    const auto mounts = [](const core::StageSnapshot& snapshot) {
        std::map<core::StageOccurrenceId, std::pair<core::LayoutId, core::RenderSurfaceId>> result;
        for (const auto& stage : snapshot.stages)
            for (const auto& node : stage.nodes)
                for (const auto& attachment : node.attachments)
                    if (const auto* panel = std::get_if<core::LayoutSurface>(&attachment))
                        result.emplace(node.occurrence, std::pair{panel->layout, panel->surface});
        return result;
    };
    return mounts(left) == mounts(right);
}

core::Result<std::shared_ptr<const FocusedStageTextFonts>, core::Diagnostics>
prepare_focused_text_fonts(const core::editor::FocusedEditorDocumentRequest& request,
                           const core::editor::TypedEditorStagePreviewDocument& document)
{
    using Result = core::Result<std::shared_ptr<const FocusedStageTextFonts>, core::Diagnostics>;
    if (!document.localization)
        return Result::failure({error("editor_preview.text_localization_missing",
                                      "Focused Stage Text requires its admitted locale catalog.")});
    const auto& localization = *document.localization;
    const auto typography = document.typography.value_or(core::compiled::Typography{});
    auto fonts = std::make_shared<FocusedStageTextFonts>();
    auto& config = fonts->config;
    const auto& locale = localization.default_locale;
    const auto active =
        std::ranges::find(localization.locales, locale, &core::compiled::LocaleDefinition::locale);
    if (active == localization.locales.end())
        return Result::failure(
            {error("editor_preview.text_locale_invalid", "Unknown focused locale.")});
    auto base = core::compiled::resolve_typography(typography, localization, locale, std::nullopt);
    if (!base)
        return Result::failure(std::move(base).error());
    config.locale_styles.emplace(locale, std::move(base).value());
    for (const auto& [id, _] : typography.styles) {
        auto style = core::compiled::resolve_typography(typography, localization, locale, id);
        if (!style)
            return Result::failure(std::move(style).error());
        config.named_styles[locale].emplace(id.text(), std::move(style).value());
    }
    config.select_locale(locale);
    for (const auto& family : active->font_stack)
        config.fallback_aliases.push_back(family.text());
    std::map<std::string, FontDesc> faces;
    for (const auto& resource : request.resources)
        if (resource.kind == "font" && resource.source_kind == "authoring-asset" &&
            resource.asset_id)
            faces.emplace(*resource.asset_id, FontDesc{.asset_path = resource.logical_path});
        else if (resource.kind == "image" && resource.source_kind == "authoring-asset" &&
                 resource.asset_id)
            config.text_texture_sources.emplace(
                *resource.asset_id,
                std::pair{resource.logical_path, resource.sampling == "nearest"
                                                     ? MaterialTextureSampler::ClampNearest
                                                     : MaterialTextureSampler::ClampLinear});
    const auto face = [&](const std::optional<core::AssetId>& id) -> std::optional<FontDesc> {
        if (!id)
            return std::nullopt;
        const auto found = faces.find(id->text());
        return found == faces.end() ? std::nullopt : std::optional<FontDesc>(found->second);
    };
    for (const auto& [id, family] : typography.font_families) {
        const auto regular = face(family.regular);
        const auto bold = face(family.bold);
        const auto italic = face(family.italic);
        const auto bold_italic = face(family.bold_italic);
        if (!regular || (family.bold && !bold) || (family.italic && !italic) ||
            (family.bold_italic && !bold_italic))
            return Result::failure({error(
                "editor_preview.text_font_missing",
                "Focused Font Family faces are outside the admitted manifest: " + id.text())});
        config.families.push_back({.alias = id.text(),
                                   .regular = *regular,
                                   .bold = bold,
                                   .italic = italic,
                                   .bold_italic = bold_italic,
                                   .synthetic_styles = family.synthetic_styles});
    }
    for (const auto& family : config.families) {
        // Do not replace an alias owned by the published candidate. The
        // request and its glyph layout retain this unique private family.
        const auto alias = "__focused-text/" + request.project_instance_id + "/" +
                           std::to_string(request.apply_sequence) + "/" + family.alias;
        fonts->requests.emplace(
            family.alias,
            assets::FontAssetRequest{
                .alias = alias,
                .source_path = std::nullopt,
                .private_family = FontFamilyDesc{.alias = alias,
                                                 .regular = family.regular,
                                                 .bold = family.bold,
                                                 .italic = family.italic,
                                                 .bold_italic = family.bold_italic,
                                                 .synthetic_styles = family.synthetic_styles}});
    }
    return Result::success(std::move(fonts));
}

std::vector<script::DataAssetBinding>
data_asset_bindings(const core::editor::FocusedEditorDocumentRequest& request)
{
    std::vector<script::DataAssetBinding> result;
    for (const auto& resource : request.resources) {
        if (resource.source_kind != "authoring-asset" || resource.kind != "data" ||
            !resource.asset_id || !core::is_json_data_asset_path(resource.logical_path))
            continue;
        auto id = core::AssetId::create(*resource.asset_id);
        if (id)
            result.push_back({std::move(id).value(), resource.logical_path});
    }
    return result;
}

core::Diagnostics script_error(const script::ScriptError& value)
{
    return {error("editor_preview.focused_lua_failed",
                  value.traceback.empty() ? value.message : value.traceback, value.chunk)};
}

core::Diagnostics unadmitted(std::string operation)
{
    return {error("editor_preview.focused_lua_query_unadmitted",
                  std::move(operation) + " is not admitted by the focused document")};
}

std::string_view shader_variant_name(core::editor::EditorPreviewShaderVariant variant) noexcept
{
    switch (variant) {
    case core::editor::EditorPreviewShaderVariant::Glsl330:
        return "glsl-330";
    case core::editor::EditorPreviewShaderVariant::Essl300:
        return "essl-300";
    case core::editor::EditorPreviewShaderVariant::Metal:
        return "metal";
    }
    return {};
}

void upsert_preview_material(ShaderMaterialProject& project, std::string material_id,
                             std::string shader_id)
{
    project.materials.erase(std::remove_if(project.materials.begin(), project.materials.end(),
                                           [&](const MaterialDefinition& material) {
                                               return material.id.string() == material_id;
                                           }),
                            project.materials.end());
    MaterialDefinition material;
    material.id = MaterialId(std::move(material_id));
    material.role = ShaderRole::RmlUiDecorator;
    material.shader = ShaderId(std::move(shader_id));
    material.display_name = "Editor Preview Shader Material";
    project.materials.push_back(std::move(material));
}

void replace_all(std::string& value, std::string_view needle, std::string_view replacement)
{
    if (needle.empty())
        return;
    std::size_t position = 0;
    while ((position = value.find(needle, position)) != std::string::npos) {
        value.replace(position, needle.size(), replacement);
        position += replacement.size();
    }
}

std::string static_layout_default_style(const assets::AssetManager& assets, std::string prefix = {})
{
    const auto& alias = assets.font_config().default_alias;
    std::string family = alias == kSystemFontAlias ? std::string(kSystemFontDisplayName) : alias;
    replace_all(family, "\\", "\\\\");
    replace_all(family, "'", "\\'");
    // A one-shot document has no shell stylesheet to inherit from. Use
    // the same Project default/system font, before authored CSS overrides.
    prefix += "\nbody { font-family: '" + family + "'; }\n";
    return prefix;
}

core::editor::TypedFocusedRoomLayoutDefinition
standalone_layout_definition(const core::editor::TypedEditorLayoutPreviewDocument& document,
                             std::string rcss_prefix)
{
    using Definition = core::editor::TypedFocusedRoomLayoutDefinition;
    const bool fragment = document.layout_kind == core::editor::EditorPreviewLayoutKind::Fragment;
    return {
        .instance_id = "standalone-layout-preview",
        .layout_id = document.layout_id,
        .source_kind = Definition::SourceKind::Authored,
        .layout_kind =
            fragment ? Definition::LayoutKind::Fragment : Definition::LayoutKind::Document,
        .mount_kind = Definition::MountKind::GameHud,
        .overlay_id = std::nullopt,
        .placement_id = std::nullopt,
        .template_id = document.template_id,
        .source_url = document.source_url,
        .default_parent = document.default_parent,
        .scoped_styles = document.scoped_styles,
        .script_namespace = document.script_namespace,
        .rml = document.rml,
        .rcss = document.rcss,
        .lua = document.lua,
        .scale_policy = document.environment.scale_policy,
        .order = 0,
        .visible = true,
        .script_enabled = document.script_enabled,
        .contains_dedicated_lua_source =
            document.script_enabled &&
            (document.lua.kind ==
                 core::editor::TypedEditorLayoutSourceComponent::Kind::LogicalAsset ||
             !document.lua.value.empty()),
        .contains_executable_rml_lua = false,
        .rcss_prefix = std::move(rcss_prefix),
        .standalone_fragment_host = fragment,
        .synthetic_semantic_mount = true,
        .contract = document.contract,
        .preview_inputs = document.preview_inputs,
        .preview_state = document.preview_state,
        .preview_hud = document.preview_hud,
    };
}

core::editor::TypedFocusedRoomLayoutDefinition
shader_layout_definition(const core::editor::TypedEditorShaderPreviewDocument& document)
{
    constexpr std::string_view rml = R"rml(<rml>
<head><title>NovelTea Shader Preview</title></head>
<body>
    <div id="nt-shader-preview-stage">
        <div id="nt-shader-preview-square" data-preview-material="__NT_PREVIEW_MATERIAL_ID__"></div>
    </div>
</body>
</rml>
)rml";
    constexpr std::string_view rcss = R"rcss(body {
    margin: 0;
    width: 100%;
    height: 100%;
    background-color: #0f172a;
    font-family: Liberation Sans;
}

#nt-shader-preview-stage {
    position: absolute;
    left: 0;
    top: 0;
    right: 0;
    bottom: 0;
    background-color: #0f172a;
}

#nt-shader-preview-square {
    position: absolute;
    left: 50%;
    top: 50%;
    width: 256px;
    height: 256px;
    margin-left: -128px;
    margin-top: -128px;
    background-color: #1e293b;
    border: 1px #94a3b8;
    decorator: shader("__NT_PREVIEW_MATERIAL_ID__");
}
)rcss";
    std::string resolved_rml(rml);
    std::string resolved_rcss(rcss);
    replace_all(resolved_rml, "__NT_PREVIEW_MATERIAL_ID__", document.preview_material_id);
    replace_all(resolved_rcss, "__NT_PREVIEW_MATERIAL_ID__", document.preview_material_id);
    using Definition = core::editor::TypedFocusedRoomLayoutDefinition;
    return {
        .instance_id = "standalone-shader-preview",
        .layout_id = std::nullopt,
        .source_kind = Definition::SourceKind::Authored,
        .layout_kind = Definition::LayoutKind::Document,
        .mount_kind = Definition::MountKind::GameHud,
        .overlay_id = std::nullopt,
        .placement_id = std::nullopt,
        .template_id = document.template_id,
        .source_url = "preview://templates/shader-square-preview.rml",
        .default_parent = std::nullopt,
        .scoped_styles = true,
        .script_namespace = std::nullopt,
        .rml = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline,
                .value = std::move(resolved_rml)},
        .rcss = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline,
                 .value = std::move(resolved_rcss)},
        .lua = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline, .value = {}},
        .scale_policy = {},
        .order = 0,
        .visible = true,
        .script_enabled = false,
        .contains_dedicated_lua_source = false,
        .contains_executable_rml_lua = false,
        .rcss_prefix = {},
        .standalone_fragment_host = false,
        .synthetic_semantic_mount = false,
        .contract = {},
        .preview_inputs = {},
        .preview_state = std::nullopt,
        .preview_hud = std::nullopt,
    };
}

core::Result<void, core::Diagnostics>
validate_room_manifest_closure(const core::editor::FocusedEditorDocumentRequest& request,
                               const core::editor::TypedEditorRoomPreviewDocument& document)
{
    std::set<std::string> asset_ids;
    std::set<std::string> logical_paths;
    for (const auto& resource : request.resources) {
        logical_paths.insert(resource.logical_path);
        if ((resource.source_kind == "authoring-asset" ||
             resource.source_kind == "prepared-media") &&
            resource.asset_id)
            asset_ids.insert(*resource.asset_id);
    }
    core::Diagnostics diagnostics;
    const auto require_asset = [&](const std::optional<std::string>& id, std::string path) {
        if (id && !asset_ids.contains(*id))
            diagnostics.push_back(
                error("editor_preview.manifest_asset_missing",
                      "Focused Room references Asset '" + *id + "' outside the manifest.",
                      std::move(path)));
    };
    const auto require_path = [&](std::string_view path, std::string pointer) {
        if (!logical_paths.contains(std::string(path)))
            diagnostics.push_back(error("editor_preview.manifest_path_missing",
                                        "Focused Room references logical path '" +
                                            std::string(path) + "' outside the manifest.",
                                        std::move(pointer)));
    };
    const auto require_material_textures =
        [&](const std::vector<core::compiled::MaterialApplicationTextureOverride>& textures,
            std::string path) {
            for (std::size_t index = 0; index < textures.size(); ++index)
                require_asset(std::optional<std::string>{textures[index].source.text()},
                              path + "/" + std::to_string(index) + "/source/id");
        };

    require_asset(document.world.background.asset_id, "/world/background/assetId");
    require_material_textures(document.world.background.material_textures,
                              "/world/background/materialTextures");
    for (const auto& asset : document.model_assets)
        if (std::ranges::none_of(request.resources, [&](const auto& resource) {
                return resource.source_kind == "authoring-asset" && resource.kind == "model" &&
                       resource.asset_id == asset.id.text() &&
                       resource.logical_path == "project:/" + asset.path;
            }))
            diagnostics.push_back(error("editor_preview.manifest_asset_missing",
                                        "Focused Character Model is outside its prepared manifest.",
                                        "/modelCharacterCatalog/assets"));
    for (std::size_t index = 0; index < document.world.persistent_characters.size(); ++index) {
        const auto& value = document.world.persistent_characters[index];
        for (std::size_t layer = 0; layer < value.visual.layers.size(); ++layer) {
            if (const auto& visual = value.visual.layers[layer].visual;
                visual && visual->kind == "image")
                require_asset(visual->resource_id, "/world/persistentCharacters/" +
                                                       std::to_string(index) + "/visual/layers/" +
                                                       std::to_string(layer) + "/visual/assetId");
            require_material_textures(value.visual.layers[layer].material_textures,
                                      "/world/persistentCharacters/" + std::to_string(index) +
                                          "/visual/layers/" + std::to_string(layer) +
                                          "/materialTextures");
        }
    }
    for (std::size_t index = 0; index < document.world.cast.size(); ++index) {
        const auto& value = document.world.cast[index];
        for (std::size_t layer = 0; layer < value.visual.layers.size(); ++layer) {
            if (const auto& visual = value.visual.layers[layer].visual;
                visual && visual->kind == "image")
                require_asset(visual->resource_id, "/world/cast/" + std::to_string(index) +
                                                       "/visual/layers/" + std::to_string(layer) +
                                                       "/visual/assetId");
            require_material_textures(value.visual.layers[layer].material_textures,
                                      "/world/cast/" + std::to_string(index) + "/visual/layers/" +
                                          std::to_string(layer) + "/materialTextures");
        }
    }
    for (std::size_t index = 0; index < document.world.interactables.size(); ++index) {
        const auto& visual = document.world.interactables[index].visual;
        if (visual && visual->kind == "image")
            require_asset(visual->resource_id,
                          "/world/interactables/" + std::to_string(index) + "/visual/assetId");
        require_material_textures(document.world.interactables[index].material_textures,
                                  "/world/interactables/" + std::to_string(index) +
                                      "/materialTextures");
    }
    for (std::size_t index = 0; index < document.world.props.size(); ++index) {
        require_asset(document.world.props[index].asset_id,
                      "/world/props/" + std::to_string(index) + "/assetId");
        require_material_textures(document.world.props[index].material_textures,
                                  "/world/props/" + std::to_string(index) + "/materialTextures");
    }
    for (std::size_t animation_index = 0; animation_index < document.world.animations.size();
         ++animation_index) {
        const auto& animation = document.world.animations[animation_index];
        for (std::size_t motion_index = 0; motion_index < animation.motions.size();
             ++motion_index) {
            const auto& motion = animation.motions[motion_index];
            for (std::size_t frame_index = 0; frame_index < motion.frames.size(); ++frame_index)
                require_asset(motion.frames[frame_index].asset_id,
                              "/world/animations/" + std::to_string(animation_index) + "/motions/" +
                                  std::to_string(motion_index) + "/frames/" +
                                  std::to_string(frame_index) + "/assetId");
        }
    }
    for (std::size_t index = 0; index < document.world.environments.size(); ++index) {
        const auto& visual = document.world.environments[index].visual;
        if (visual && visual->kind == "image")
            require_asset(visual->resource_id,
                          "/world/environments/" + std::to_string(index) + "/visual/assetId");
        require_material_textures(document.world.environments[index].material_textures,
                                  "/world/environments/" + std::to_string(index) +
                                      "/materialTextures");
    }

    for (std::size_t index = 0; index < document.layouts.size(); ++index) {
        const auto& layout = document.layouts[index];
        if (layout.source_kind !=
            core::editor::TypedFocusedRoomLayoutDefinition::SourceKind::Authored)
            continue;
        const auto require_component =
            [&](const core::editor::TypedEditorLayoutSourceComponent& source,
                std::string_view name) {
                if (source.kind ==
                    core::editor::TypedEditorLayoutSourceComponent::Kind::LogicalAsset)
                    require_path(source.value, "/layouts/" + std::to_string(index) + "/source/" +
                                                   std::string(name) + "/logicalPath");
            };
        require_component(layout.rml, "rml");
        require_component(layout.rcss, "rcss");
        require_component(layout.lua, "lua");
    }
    if (document.composition && !document.composition->source.inline_source)
        require_path(document.composition->source.value, "/composition/source/logicalPath");
    for (std::size_t material_index = 0;
         material_index < document.shader_materials.materials.size(); ++material_index) {
        const auto& material = document.shader_materials.materials[material_index];
        if (find_shader(document.shader_materials, material.shader) == nullptr)
            diagnostics.push_back(
                error("editor_preview.material_shader_missing",
                      "Focused Material references a missing Shader.",
                      "/shaderMaterials/materials/" + std::to_string(material_index) + "/shader"));
        for (std::size_t texture_index = 0; texture_index < material.textures.size();
             ++texture_index) {
            const auto& source = material.textures[texture_index].source;
            if (source.empty())
                continue;
            require_path(source, "/shaderMaterials/materials/" + std::to_string(material_index) +
                                     "/textures/" + std::to_string(texture_index) + "/source");
        }
    }
    if (!diagnostics.empty())
        return core::Result<void, core::Diagnostics>::failure(std::move(diagnostics));
    return core::Result<void, core::Diagnostics>::success();
}

template<class Id> Id decoded_id(const std::string& value);

class FocusedRoomQueryProvider final : public runtime::RuntimeQueryProvider {
public:
    FocusedRoomQueryProvider(const core::editor::TypedFocusedRoomLuaAdmission& admission,
                             const core::editor::TypedFocusedRoomQueryState& state,
                             runtime::CapabilityGeneration generation)
        : m_state(state), m_generation(generation)
    {
        m_variables.insert(admission.variable_ids.begin(), admission.variable_ids.end());
        m_locations.insert(admission.interactable_location_ids.begin(),
                           admission.interactable_location_ids.end());
        for (const auto& value : admission.definitions)
            m_definitions.insert(value.collection + "\n" + value.id);
        for (const auto& value : admission.properties)
            m_properties.insert(value.owner_kind + "\n" + value.owner_id + "\n" +
                                value.property_id);
    }

    void close() noexcept override { m_active = false; }
    void set_generation(runtime::CapabilityGeneration generation) noexcept
    {
        m_generation = generation;
    }
    bool active(runtime::CapabilityGeneration generation) const noexcept override
    {
        return m_active && generation == m_generation;
    }

    core::Result<core::ProjectDefinitionSummary, core::Diagnostics>
    definition(core::ProjectDefinitionKind kind, std::string id) const override
    {
        const auto collection = [](core::ProjectDefinitionKind value) -> std::string_view {
            using K = core::ProjectDefinitionKind;
            switch (value) {
            case K::Room:
                return "rooms";
            case K::Scene:
                return "scenes";
            case K::Dialogue:
                return "dialogues";
            case K::Character:
                return "characters";
            case K::Interactable:
                return "interactables";
            case K::Verb:
                return "verbs";
            case K::Interaction:
                return "interactions";
            case K::Map:
                return "maps";
            }
            return {};
        }(kind);
        if (!m_definitions.contains(std::string(collection) + "\n" + id))
            return core::Result<core::ProjectDefinitionSummary, core::Diagnostics>::failure(
                unadmitted("definition query"));
        const auto found = std::find_if(
            m_state.definitions.begin(), m_state.definitions.end(),
            [&](const auto& value) { return value.collection == collection && value.id == id; });
        if (found == m_state.definitions.end())
            return core::Result<core::ProjectDefinitionSummary, core::Diagnostics>::failure(
                {error("editor_preview.focused_definition_missing",
                       "Admitted focused definition is missing from deterministic query state")});
        return core::Result<core::ProjectDefinitionSummary, core::Diagnostics>::success(
            {kind, std::move(id), found->display_name});
    }

    core::Result<core::RuntimeValue, core::Diagnostics>
    global_property(const core::PropertyId& id) const override
    {
        if (!m_variables.contains(id.text()))
            return core::Result<core::RuntimeValue, core::Diagnostics>::failure(
                unadmitted("Global Property read"));
        const auto found = std::find_if(m_state.variables.begin(), m_state.variables.end(),
                                        [&](const auto& value) { return value.id == id.text(); });
        if (found == m_state.variables.end())
            return core::Result<core::RuntimeValue, core::Diagnostics>::failure(
                {error("editor_preview.focused_variable_missing",
                       "Admitted focused Variable is missing from deterministic query state")});
        return core::Result<core::RuntimeValue, core::Diagnostics>::success(std::visit(
            [](const auto& value) -> core::RuntimeValue { return value; }, found->value));
    }

    core::Result<core::PropertyLookupResult, core::Diagnostics>
    property(const core::PropertyOwnerRef& owner, const core::PropertyId& property) const override
    {
        const auto identity = std::visit(
            [&](const auto& id) {
                std::string kind;
                std::string owner_id;
                using T = std::decay_t<decltype(id)>;
                if constexpr (std::is_same_v<T, core::RoomId>)
                    kind = "room";
                else if constexpr (std::is_same_v<T, core::CharacterId>)
                    kind = "character";
                else if constexpr (std::is_same_v<T, core::InteractableInstanceId>)
                    kind = "interactable";
                else if constexpr (std::is_same_v<T, core::RoomFeatureRef>) {
                    kind = "feature";
                    owner_id = "room:" + id.room.text() + "/feature:" + id.feature_id.text();
                } else if constexpr (std::is_same_v<T, core::InteractableFeatureRef>) {
                    kind = "feature";
                    owner_id = "interactable:" + id.interactable.text() +
                               "/feature:" + id.feature_id.text();
                }
                if constexpr (!std::is_same_v<T, core::RoomFeatureRef> &&
                              !std::is_same_v<T, core::InteractableFeatureRef>)
                    owner_id = id.text();
                return kind + "\n" + owner_id + "\n" + property.text();
            },
            owner);
        if (!m_properties.contains(identity))
            return core::Result<core::PropertyLookupResult, core::Diagnostics>::failure(
                unadmitted("property read"));
        const auto found = std::find_if(
            m_state.properties.begin(), m_state.properties.end(), [&](const auto& value) {
                return value.identity.owner_kind + "\n" + value.identity.owner_id + "\n" +
                           value.identity.property_id ==
                       identity;
            });
        if (found == m_state.properties.end())
            return core::Result<core::PropertyLookupResult, core::Diagnostics>::failure(
                {error("editor_preview.focused_property_missing",
                       "Admitted focused property is missing from deterministic query state")});
        if (found->missing)
            return core::Result<core::PropertyLookupResult, core::Diagnostics>::success(
                core::MissingPropertyValue{core::property_target(owner), property});
        return core::Result<core::PropertyLookupResult, core::Diagnostics>::success(
            core::RuntimeValue{std::visit(
                [](const auto& value) -> core::RuntimeValue { return value; }, found->value)});
    }

    core::Result<core::compiled::InteractableLocation, core::Diagnostics>
    interactable_location(const core::InteractableInstanceId& interactable) const override
    {
        if (!m_locations.contains(interactable.text()))
            return core::Result<core::compiled::InteractableLocation, core::Diagnostics>::failure(
                unadmitted("Interactable location query"));
        const auto found = std::find_if(
            m_state.interactable_locations.begin(), m_state.interactable_locations.end(),
            [&](const auto& value) { return value.interactable_id == interactable.text(); });
        if (found == m_state.interactable_locations.end())
            return core::Result<core::compiled::InteractableLocation, core::Diagnostics>::failure(
                {error(
                    "editor_preview.focused_location_missing",
                    "Admitted Interactable location is missing from deterministic query state")});
        return core::Result<core::compiled::InteractableLocation, core::Diagnostics>::success(
            found->location);
    }

    core::Result<core::CharacterWorldLocation, core::Diagnostics>
    character_location(const core::CharacterId& character) const override
    {
        const auto found = std::ranges::find(
            m_state.character_locations, character.text(),
            &core::editor::TypedFocusedRoomQueryState::CharacterLocation::character_id);
        if (found != m_state.character_locations.end())
            return core::Result<core::CharacterWorldLocation, core::Diagnostics>::success(
                found->location);
        return core::Result<core::CharacterWorldLocation, core::Diagnostics>::failure(
            unadmitted("Character location query"));
    }

private:
    core::editor::TypedFocusedRoomQueryState m_state;
    runtime::CapabilityGeneration m_generation;
    bool m_active = true;
    std::unordered_set<std::string> m_variables;
    std::unordered_set<std::string> m_definitions;
    std::unordered_set<std::string> m_properties;
    std::unordered_set<std::string> m_locations;
};

class FocusedCursorCommandProvider final : public runtime::RuntimeCursorCommandProvider {
public:
    FocusedCursorCommandProvider(
        std::shared_ptr<runtime::RuntimeQueryProvider> owner,
        std::function<core::Result<void, core::Diagnostics>(std::string)> set_cursor,
        std::function<core::Result<void, core::Diagnostics>(
            core::AssetId, std::optional<std::uint32_t>, std::optional<std::uint32_t>)>
            set_cursor_image,
        std::function<core::Result<void, core::Diagnostics>()> clear_cursor)
        : m_owner(std::move(owner)), m_set_cursor(std::move(set_cursor)),
          m_set_cursor_image(std::move(set_cursor_image)), m_clear_cursor(std::move(clear_cursor))
    {
    }

    [[nodiscard]] bool active(runtime::CapabilityGeneration generation) const noexcept override
    {
        return m_owner && m_owner->active(generation);
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) override
    {
        return m_set_cursor
                   ? m_set_cursor(std::move(name))
                   : core::Result<void, core::Diagnostics>::failure(unadmitted("cursor command"));
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) override
    {
        return m_set_cursor_image ? m_set_cursor_image(std::move(asset), hotspot_x, hotspot_y)
                                  : core::Result<void, core::Diagnostics>::failure(
                                        unadmitted("cursor image command"));
    }

    [[nodiscard]] core::Result<void, core::Diagnostics> clear_gameplay_cursor() override
    {
        return m_clear_cursor ? m_clear_cursor()
                              : core::Result<void, core::Diagnostics>::failure(
                                    unadmitted("cursor clear command"));
    }

private:
    std::shared_ptr<runtime::RuntimeQueryProvider> m_owner;
    std::function<core::Result<void, core::Diagnostics>(std::string)> m_set_cursor;
    std::function<core::Result<void, core::Diagnostics>(core::AssetId, std::optional<std::uint32_t>,
                                                        std::optional<std::uint32_t>)>
        m_set_cursor_image;
    std::function<core::Result<void, core::Diagnostics>()> m_clear_cursor;
};

FocusedContentKind owner_kind(core::editor::FocusedEditorDocumentKind kind)
{
    switch (kind) {
    case core::editor::FocusedEditorDocumentKind::Layout:
        return FocusedContentKind::Layout;
    case core::editor::FocusedEditorDocumentKind::Shader:
        return FocusedContentKind::Shader;
    case core::editor::FocusedEditorDocumentKind::Stage:
        return FocusedContentKind::Stage;
    }
    return FocusedContentKind::None;
}

template<class Id> Id decoded_id(const std::string& value)
{
    auto decoded = Id::create(value);
    assert(decoded);
    return *decoded.value_if();
}

core::compiled::Visual
focused_visual(const core::editor::TypedFocusedRoomWorldDefinition::Visual& value)
{
    if (value.kind == "image")
        return core::compiled::ImageVisual{decoded_id<core::AssetId>(value.resource_id)};
    return core::compiled::AnimationVisual{
        decoded_id<core::AnimationId>(value.resource_id),
        value.motion_id ? std::optional{decoded_id<core::AnimationMotionId>(*value.motion_id)}
                        : std::nullopt,
        value.playback};
}

core::Result<bool, core::Diagnostics>
compare_scalar(const core::editor::TypedFocusedRoomQueryState& state,
               const core::editor::TypedFocusedCondition& condition, script::ScriptRuntime& scripts,
               script::ScriptEnvironmentHandle environment, runtime::RuntimeQueryProvider& provider,
               runtime::CapabilityGeneration generation)
{
    if (condition.kind == core::editor::TypedFocusedCondition::Kind::Always)
        return core::Result<bool, core::Diagnostics>::success(true);
    if (condition.kind == core::editor::TypedFocusedCondition::Kind::All) {
        for (const auto& child : condition.conditions) {
            auto result = compare_scalar(state, child, scripts, environment, provider, generation);
            const auto* value = result.value_if();
            if (value == nullptr)
                return result;
            if (!*value)
                return core::Result<bool, core::Diagnostics>::success(false);
        }
        return core::Result<bool, core::Diagnostics>::success(true);
    }
    if (condition.kind == core::editor::TypedFocusedCondition::Kind::Any) {
        for (const auto& child : condition.conditions) {
            auto result = compare_scalar(state, child, scripts, environment, provider, generation);
            const auto* value = result.value_if();
            if (value == nullptr)
                return result;
            if (*value)
                return core::Result<bool, core::Diagnostics>::success(true);
        }
        return core::Result<bool, core::Diagnostics>::success(false);
    }
    if (condition.kind == core::editor::TypedFocusedCondition::Kind::Not) {
        if (condition.conditions.size() != 1)
            return core::Result<bool, core::Diagnostics>::failure(
                {error("editor_preview.focused_condition_invalid",
                       "Focused Not Condition must contain exactly one child")});
        auto result = compare_scalar(state, condition.conditions.front(), scripts, environment,
                                     provider, generation);
        const auto* value = result.value_if();
        return value ? core::Result<bool, core::Diagnostics>::success(!*value) : result;
    }
    if (condition.kind == core::editor::TypedFocusedCondition::Kind::RuntimeOnly)
        return core::Result<bool, core::Diagnostics>::failure({error(
            "editor_preview.runtime_condition_requires_full_preview",
            "Focused Room preview cannot evaluate runtime-only Condition kind '" +
                condition.runtime_condition_kind + "'; use full Play preview for this state")});
    if (condition.kind == core::editor::TypedFocusedCondition::Kind::LuaPredicate) {
        runtime::RuntimeCapabilityIssuer issuer(provider, generation);
        const auto capabilities =
            issuer.issue(runtime::RuntimeCapabilityProfile::SynchronousExpression);
        if (!capabilities)
            return core::Result<bool, core::Diagnostics>::failure(
                {error("editor_preview.focused_lua_capabilities_failed",
                       "Focused Lua expression capabilities could not be issued")});
        runtime::ScriptInvocationRequest request{.source = condition.lua_source,
                                                 .chunk_name = "focused-room-condition",
                                                 .owner = std::nullopt,
                                                 .invocation = std::nullopt,
                                                 .source_context = {},
                                                 .result_kind =
                                                     runtime::ScriptInvocationResultKind::Boolean,
                                                 .asset_path = std::nullopt};
        auto result = scripts.invoke_in_environment(environment, request, *capabilities);
        if (!result)
            return core::Result<bool, core::Diagnostics>::failure(script_error(result.error()));
        const auto* completed = std::get_if<runtime::ScriptInvocationCompleted>(result.value_if());
        if (completed == nullptr)
            return core::Result<bool, core::Diagnostics>::failure(
                {error("editor_preview.focused_lua_completion_invalid",
                       "Focused Lua predicate did not complete synchronously")});
        if (const auto* value = std::get_if<bool>(&completed->value))
            return core::Result<bool, core::Diagnostics>::success(*value);
        return core::Result<bool, core::Diagnostics>::failure(
            {error("editor_preview.focused_lua_result_invalid",
                   "Focused Lua predicate did not return a Boolean")});
    }
    const auto found =
        std::find_if(state.variables.begin(), state.variables.end(),
                     [&](const auto& variable) { return variable.id == condition.variable_id; });
    if (found == state.variables.end())
        return core::Result<bool, core::Diagnostics>::failure(
            {error("editor_preview.room_variable_missing",
                   "Focused Room condition references a missing deterministic Variable.")});

    const auto truthy = [](const core::editor::TypedFocusedScalar& value) {
        return std::visit(
            [](const auto& current) {
                using T = std::decay_t<decltype(current)>;
                if constexpr (std::is_same_v<T, std::monostate>)
                    return false;
                else if constexpr (std::is_same_v<T, bool>)
                    return current;
                else if constexpr (std::is_arithmetic_v<T>)
                    return current != 0;
                else
                    return !current.empty();
            },
            value);
    };
    if (condition.comparison_operator == "truthy")
        return core::Result<bool, core::Diagnostics>::success(truthy(found->value));
    if (condition.comparison_operator == "falsy")
        return core::Result<bool, core::Diagnostics>::success(!truthy(found->value));
    if (!condition.value)
        return core::Result<bool, core::Diagnostics>::failure(
            {error("editor_preview.room_variable_operand_missing",
                   "Focused Room comparison is missing its operand.")});

    const auto equal = [&]() {
        if (found->value.index() == condition.value->index())
            return found->value == *condition.value;
        const auto numeric = [](const auto& value) -> std::optional<double> {
            return std::visit(
                [](const auto& current) -> std::optional<double> {
                    using T = std::decay_t<decltype(current)>;
                    if constexpr (std::is_same_v<T, std::int64_t> || std::is_same_v<T, double>)
                        return static_cast<double>(current);
                    return std::nullopt;
                },
                value);
        };
        const auto left = numeric(found->value);
        const auto right = numeric(*condition.value);
        return left && right && *left == *right;
    }();
    if (condition.comparison_operator == "equal")
        return core::Result<bool, core::Diagnostics>::success(equal);
    if (condition.comparison_operator == "not-equal")
        return core::Result<bool, core::Diagnostics>::success(!equal);

    const auto order = std::visit(
        [](const auto& left, const auto& right) -> std::optional<int> {
            using L = std::decay_t<decltype(left)>;
            using R = std::decay_t<decltype(right)>;
            if constexpr ((std::is_same_v<L, std::int64_t> || std::is_same_v<L, double>) &&
                          (std::is_same_v<R, std::int64_t> || std::is_same_v<R, double>)) {
                const double a = static_cast<double>(left);
                const double b = static_cast<double>(right);
                return a < b ? -1 : a > b ? 1 : 0;
            } else if constexpr (std::is_same_v<L, std::string> && std::is_same_v<R, std::string>) {
                return left < right ? -1 : left > right ? 1 : 0;
            }
            return std::nullopt;
        },
        found->value, *condition.value);
    if (!order)
        return core::Result<bool, core::Diagnostics>::failure(
            {error("editor_preview.room_variable_comparison_invalid",
                   "Focused Room ordered comparison uses incompatible values.")});
    const bool result = condition.comparison_operator == "less"            ? *order < 0
                        : condition.comparison_operator == "less-equal"    ? *order <= 0
                        : condition.comparison_operator == "greater"       ? *order > 0
                        : condition.comparison_operator == "greater-equal" ? *order >= 0
                                                                           : false;
    return core::Result<bool, core::Diagnostics>::success(result);
}

std::string lua_quote(std::string_view value)
{
    std::string result{"\""};
    for (const char character : value) {
        if (character == '\\' || character == '"')
            result.push_back('\\');
        result.push_back(character);
    }
    result.push_back('"');
    return result;
}

class FocusedRoomComposition final : public core::RoomCompositionCallback {
public:
    FocusedRoomComposition(const core::editor::TypedFocusedRoomCompositionDefinition& definition,
                           const core::editor::TypedFocusedRoomLuaAdmission& admission,
                           script::ScriptRuntime& scripts,
                           script::ScriptEnvironmentHandle environment,
                           runtime::RuntimeQueryProvider& provider,
                           runtime::CapabilityGeneration generation,
                           const core::SpatialDefinitions* spatial) noexcept
        : m_definition(definition), m_admission(admission), m_scripts(scripts),
          m_environment(environment), m_provider(provider), m_generation(generation),
          m_spatial(spatial)
    {
    }

    core::Result<void, core::Diagnostics> compose(const core::RoomVisitContext& visit,
                                                  core::RoomPresentationDraft& draft) override
    {
        std::unordered_set<std::string> characters(
            m_admission.composition_draft_character_ids.begin(),
            m_admission.composition_draft_character_ids.end());
        std::unordered_set<std::string> interactables(
            m_admission.composition_draft_interactable_ids.begin(),
            m_admission.composition_draft_interactable_ids.end());
        runtime::RoomCompositionDraftAccess access(draft, std::move(characters),
                                                   std::move(interactables), m_spatial);
        runtime::RuntimeCapabilityIssuer issuer(m_provider, m_generation);
        const auto capabilities = issuer.issue_room_composition(access);
        struct Close final {
            runtime::RoomCompositionDraftAccess& access;
            ~Close() { access.close(); }
        } close{access};

        std::string module_source;
        if (m_definition.source.inline_source) {
            module_source = m_definition.source.value;
        } else {
            auto loaded = m_scripts.read_script_source(m_definition.source.value);
            if (!loaded)
                return core::Result<void, core::Diagnostics>::failure({error(
                    "editor_preview.focused_composition_load_failed", loaded.error().message)});
            module_source = std::move(*loaded.value_if());
        }

        std::string invocation =
            "local __module = (function()\n" + module_source +
            "\nend)(); if type(__module) ~= 'table' then "
            "error('Room Hook Registry module must return a table') end; "
            "local __handler = __module[" +
            lua_quote(m_definition.export_name) +
            "]; if type(__handler) ~= 'function' then error('Room Resolve hook export is not "
            "callable') end; "
            "local context = { room = " +
            lua_quote(visit.room.text()) + ", visit_index = " + std::to_string(visit.visit_index) +
            ", entry_sequence = " + std::to_string(visit.entry_sequence) + ", entry_cause = " +
            lua_quote(visit.entry_cause == core::RoomEntryCause::Entrypoint ? "entrypoint"
                      : visit.entry_cause == core::RoomEntryCause::NavigationAttempt
                          ? "navigation-attempt"
                          : "directed-room-change");
        if (visit.source_room)
            invocation += ", source_room = " + lua_quote(visit.source_room->text());
        if (visit.entry_exit)
            invocation += ", entry_room = " + lua_quote(visit.entry_exit->room.text()) +
                          ", entry_exit = " + lua_quote(visit.entry_exit->exit_id.text());
        invocation += " }; __handler(context, noveltea.room_presentation)";
        runtime::ScriptInvocationRequest call{.source = std::move(invocation),
                                              .chunk_name = "focused-room-compose-call",
                                              .owner = std::nullopt,
                                              .invocation = std::nullopt,
                                              .source_context = {},
                                              .result_kind =
                                                  runtime::ScriptInvocationResultKind::None,
                                              .asset_path = std::nullopt};
        auto invoked = m_scripts.invoke_in_environment(m_environment, call, capabilities);
        if (!invoked)
            return core::Result<void, core::Diagnostics>::failure(script_error(invoked.error()));
        if (!std::holds_alternative<runtime::ScriptInvocationCompleted>(*invoked.value_if()))
            return core::Result<void, core::Diagnostics>::failure(
                {error("editor_preview.focused_composition_yielded",
                       "Focused Room composition must complete synchronously")});
        return core::Result<void, core::Diagnostics>::success();
    }

private:
    const core::editor::TypedFocusedRoomCompositionDefinition& m_definition;
    const core::editor::TypedFocusedRoomLuaAdmission& m_admission;
    script::ScriptRuntime& m_scripts;
    script::ScriptEnvironmentHandle m_environment;
    runtime::RuntimeQueryProvider& m_provider;
    runtime::CapabilityGeneration m_generation;
    const core::SpatialDefinitions* m_spatial;
};

core::Result<std::pair<core::RoomPresentationResolution,
                       std::vector<core::editor::TypedFocusedRoomLayoutDefinition>>,
             core::Diagnostics>
resolve_focused_room(const core::editor::TypedEditorRoomPreviewDocument& document,
                     script::ScriptRuntime& scripts, script::ScriptEnvironmentHandle environment,
                     runtime::RuntimeQueryProvider& provider,
                     runtime::CapabilityGeneration generation)
{
    core::RoomPresentationDefinitionView definition{
        .room = decoded_id<core::RoomId>(document.room_id),
        .background = {.asset = document.world.background.asset_id
                                    ? std::optional{decoded_id<core::AssetId>(
                                          *document.world.background.asset_id)}
                                    : std::nullopt,
                       .color = document.world.background.color,
                       .fit = document.world.background.fit == "contain"
                                  ? core::compiled::BackgroundFit::Contain
                              : document.world.background.fit == "stretch"
                                  ? core::compiled::BackgroundFit::Stretch
                              : document.world.background.fit == "center"
                                  ? core::compiled::BackgroundFit::Center
                                  : core::compiled::BackgroundFit::Cover,
                       .material = document.world.background.material_id
                                       ? std::optional{decoded_id<core::MaterialId>(
                                             *document.world.background.material_id)}
                                       : std::nullopt,
                       .material_parameters = document.world.background.material_parameters,
                       .material_textures = document.world.background.material_textures},
        .description = 0,
        .description_markup =
            document.ui.description.markup == core::editor::TypedFocusedText::Markup::ActiveText
                ? core::TextMarkup::ActiveText
                : core::TextMarkup::Plain,
        .character_defaults = {},
        .overlays = {},
        .cast = {},
        .interactables = {},
        .props = {},
        .environments = {},
        .placements = {},
        .exits = {},
    };
    std::vector<const core::editor::TypedFocusedCondition*> conditions;
    std::vector<const core::editor::TypedFocusedText*> texts{&document.ui.description};
    const auto condition_token = [&](const auto& condition) {
        conditions.push_back(&condition);
        return conditions.size() - 1;
    };
    const auto text_token = [&](const auto& text) {
        texts.push_back(&text);
        return texts.size() - 1;
    };
    const auto add_character_defaults = [&](const std::string& character_id, const auto& visual) {
        const auto character = decoded_id<core::CharacterId>(character_id);
        if (std::none_of(definition.character_defaults.begin(), definition.character_defaults.end(),
                         [&](const auto& current) { return current.character == character; }))
            definition.character_defaults.push_back(
                {character, decoded_id<core::CharacterPresentationProfileId>(visual.profile_id),
                 decoded_id<core::CharacterPoseId>(visual.resolved_pose_id),
                 decoded_id<core::CharacterExpressionId>(visual.expression_id),
                 visual.appearance_id
                     ? std::optional{decoded_id<core::CharacterAppearanceId>(*visual.appearance_id)}
                     : std::nullopt,
                 visual.idle_id ? std::optional{decoded_id<core::CharacterIdleId>(*visual.idle_id)}
                                : std::nullopt});
    };
    for (const auto& character : document.world.persistent_characters)
        add_character_defaults(character.character_id, character.visual);
    for (const auto& cast : document.world.cast)
        add_character_defaults(cast.character_id, cast.visual);
    if (document.spatial) {
        const auto room = decoded_id<core::RoomId>(document.room_id);
        const auto& spatial = *document.spatial->definitions;
        if (const auto* mounts = core::room_configuration_mounts(spatial, room, nullptr))
            for (const auto& mount : *mounts) {
                const auto stage = spatial.stages.find(mount.stage);
                if (stage == spatial.stages.end())
                    continue;
                core::RoomStageResolveDraft draft{mount.stage, mount.slot, {}};
                const auto collect = [&](const auto& self,
                                         const std::vector<core::StageNode>& nodes,
                                         core::StageNodePath parent) -> void {
                    for (const auto& node : nodes) {
                        auto path = parent;
                        path.push_back(node.id);
                        core::StageNodeResolveFields fields;
                        for (const auto& attachment : node.attachments)
                            if (const auto* light = std::get_if<core::Light>(&attachment))
                                fields.light = *light;
                            else if (const auto* camera = std::get_if<core::Camera>(&attachment))
                                fields.camera_lens = core::camera_lens(camera->projection);
                            else if (const auto* source =
                                         std::get_if<core::AudioSource>(&attachment))
                                fields.audio_source =
                                    std::make_shared<const core::AudioSource>(*source);
                            else if (const auto* model = std::get_if<core::Model>(&attachment);
                                     model && !model->character)
                                fields.model = std::make_shared<const core::Model>(*model);
                        draft.nodes.emplace(path, std::move(fields));
                        self(self, node.children, std::move(path));
                    }
                };
                collect(collect, stage->second.nodes, {});
                definition.stage_drafts.push_back(std::move(draft));
            }
    }
    for (const auto& placement : document.world.placements)
        definition.placements.push_back(
            {decoded_id<core::RoomPlacementId>(placement.id),
             {placement.bounds.x, placement.bounds.y, placement.bounds.width,
              placement.bounds.height},
             placement.label ? std::optional{text_token(*placement.label)} : std::nullopt,
             placement.label &&
                     placement.label->markup == core::editor::TypedFocusedText::Markup::ActiveText
                 ? core::TextMarkup::ActiveText
                 : core::TextMarkup::Plain,
             placement.layout_id ? std::optional{decoded_id<core::LayoutId>(*placement.layout_id)}
                                 : std::nullopt,
             placement.layout_order});
    for (const auto& overlay : document.world.overlays)
        definition.overlays.push_back({decoded_id<core::RoomOverlayId>(overlay.overlay_id),
                                       decoded_id<core::LayoutId>(overlay.layout_id),
                                       condition_token(overlay.condition), overlay.visible,
                                       overlay.order});
    for (const auto& cast : document.world.cast)
        definition.cast.push_back(
            {decoded_id<core::RoomCastEntryId>(cast.entry_id),
             decoded_id<core::CharacterId>(cast.character_id), condition_token(cast.condition),
             decoded_id<core::RoomPlacementId>(cast.placement_id),
             decoded_id<core::CharacterPresentationProfileId>(cast.visual.profile_id),
             decoded_id<core::CharacterPoseId>(cast.visual.resolved_pose_id),
             decoded_id<core::CharacterExpressionId>(cast.visual.expression_id),
             cast.visual.appearance_id ? std::optional{decoded_id<core::CharacterAppearanceId>(
                                             *cast.visual.appearance_id)}
                                       : std::nullopt,
             cast.visual.idle_id
                 ? std::optional{decoded_id<core::CharacterIdleId>(*cast.visual.idle_id)}
                 : std::nullopt,
             cast.occurrence_visible, cast.order});
    for (const auto& interactable : document.world.interactables)
        definition.interactables.push_back(
            {decoded_id<core::RoomInteractableEntryId>(interactable.occurrence_id),
             decoded_id<core::InteractableInstanceId>(interactable.interactable_id),
             condition_token(interactable.condition),
             decoded_id<core::RoomPlacementId>(interactable.placement_id),
             interactable.occurrence_visible, interactable.order});
    for (const auto& prop : document.world.props)
        definition.props.push_back(
            {decoded_id<core::RoomPropId>(prop.prop_id), condition_token(prop.condition),
             decoded_id<core::RoomPlacementId>(prop.placement_id),
             prop.asset_id ? std::optional{decoded_id<core::AssetId>(*prop.asset_id)}
                           : std::nullopt,
             prop.material_id ? std::optional{decoded_id<core::MaterialId>(*prop.material_id)}
                              : std::nullopt,
             prop.material_parameters, prop.material_textures, prop.visible, prop.order});
    for (const auto& environment : document.world.environments)
        definition.environments.push_back(
            {decoded_id<core::RoomEnvironmentId>(environment.environment_id),
             condition_token(environment.condition),
             environment.visual ? std::optional{focused_visual(*environment.visual)} : std::nullopt,
             decoded_id<core::MaterialId>(environment.material_id),
             environment.material_parameters,
             environment.material_textures,
             {environment.bounds.x, environment.bounds.y, environment.bounds.width,
              environment.bounds.height},
             environment.plane == "world-background" ? core::PresentationPlane::WorldBackground
             : environment.plane == "world-overlay"  ? core::PresentationPlane::WorldOverlay
                                                     : core::PresentationPlane::WorldContent,
             environment.order,
             environment.clock == "unscaled-presentation"
                 ? core::LayoutClockDomain::UnscaledPresentation
                 : core::LayoutClockDomain::Gameplay,
             {environment.scroll_per_second.x, environment.scroll_per_second.y},
             environment.opacity,
             environment.visible});
    const auto direction = [](const std::string& value) {
        using D = core::compiled::RoomExitDirection;
        return value == "northwest"   ? D::Northwest
               : value == "north"     ? D::North
               : value == "northeast" ? D::Northeast
               : value == "west"      ? D::West
               : value == "east"      ? D::East
               : value == "southwest" ? D::Southwest
               : value == "south"     ? D::South
               : value == "southeast" ? D::Southeast
                                      : D::Custom;
    };
    for (const auto& exit : document.ui.exits) {
        texts.push_back(nullptr);
        definition.exits.push_back({decoded_id<core::RoomExitId>(exit.exit_id),
                                    condition_token(exit.condition), direction(exit.direction),
                                    texts.size() - 1,
                                    decoded_id<core::RoomId>(exit.target_room_id)});
        // Exit labels are already resolved strings; the null token is handled below.
    }

    core::RoomPresentationStateView state;
    const auto append_character_state = [&](const core::CharacterId& id, bool enabled,
                                            bool visible) {
        if (std::none_of(state.characters.begin(), state.characters.end(),
                         [&](const auto& current) { return current.character == id; }))
            state.characters.push_back({id, enabled, visible});
    };
    for (const auto& character : document.world.persistent_characters)
        append_character_state(decoded_id<core::CharacterId>(character.character_id),
                               character.enabled, character.visible);
    for (const auto& cast : document.world.cast)
        append_character_state(decoded_id<core::CharacterId>(cast.character_id), cast.enabled,
                               cast.visible);
    for (const auto& interactable : document.world.interactables) {
        const auto id = decoded_id<core::InteractableInstanceId>(interactable.interactable_id);
        if (std::none_of(state.interactables.begin(), state.interactables.end(),
                         [&](const auto& current) { return current.interactable == id; }))
            state.interactables.push_back(
                {id, interactable.enabled, interactable.visible, true, std::nullopt});
    }

    std::vector<std::string> exit_labels;
    exit_labels.reserve(document.ui.exits.size());
    for (const auto& exit : document.ui.exits)
        exit_labels.push_back(exit.label);
    std::optional<FocusedRoomComposition> composition;
    if (document.composition)
        composition.emplace(*document.composition, document.lua_admission, scripts, environment,
                            provider, generation,
                            document.spatial ? document.spatial->definitions.get() : nullptr);
    core::RoomPresentationResolverCore resolver;
    auto resolved = resolver.resolve(
        definition, state,
        {definition.room, std::nullopt, std::nullopt, core::RoomEntryCause::Entrypoint, 1, 1},
        [&](core::RoomPresentationConditionToken token) {
            if (token >= conditions.size())
                return core::Result<bool, core::Diagnostics>::failure(
                    {error("editor_preview.room_condition_token_invalid",
                           "Focused Room condition token is invalid.")});
            return compare_scalar(document.query_state, *conditions[token], scripts, environment,
                                  provider, generation);
        },
        [&](core::RoomPresentationTextToken token) {
            if (token < texts.size() && texts[token] != nullptr) {
                if (texts[token]->source_kind ==
                    core::editor::TypedFocusedText::SourceKind::LuaExpression) {
                    runtime::RuntimeCapabilityIssuer issuer(provider, generation);
                    const auto capabilities =
                        issuer.issue(runtime::RuntimeCapabilityProfile::SynchronousExpression);
                    if (!capabilities)
                        return core::Result<std::string, core::Diagnostics>::failure(
                            {error("editor_preview.focused_lua_capabilities_failed",
                                   "Focused Lua expression capabilities could not be issued")});
                    runtime::ScriptInvocationRequest request{
                        .source = texts[token]->source,
                        .chunk_name = "focused-room-text",
                        .owner = std::nullopt,
                        .invocation = std::nullopt,
                        .source_context = {},
                        .result_kind = runtime::ScriptInvocationResultKind::String,
                        .asset_path = std::nullopt};
                    auto result =
                        scripts.invoke_in_environment(environment, request, *capabilities);
                    if (!result)
                        return core::Result<std::string, core::Diagnostics>::failure(
                            script_error(result.error()));
                    const auto* completed =
                        std::get_if<runtime::ScriptInvocationCompleted>(result.value_if());
                    if (completed != nullptr)
                        if (const auto* value = std::get_if<std::string>(&completed->value))
                            return core::Result<std::string, core::Diagnostics>::success(*value);
                    return core::Result<std::string, core::Diagnostics>::failure(
                        {error("editor_preview.focused_lua_result_invalid",
                               "Focused Lua text expression did not return a String")});
                }
                return core::Result<std::string, core::Diagnostics>::success(texts[token]->source);
            }
            const auto index = token - (texts.size() - exit_labels.size());
            if (index < exit_labels.size())
                return core::Result<std::string, core::Diagnostics>::success(exit_labels[index]);
            return core::Result<std::string, core::Diagnostics>::failure({error(
                "editor_preview.room_text_token_invalid", "Focused Room text token is invalid.")});
        },
        composition ? &*composition : nullptr);
    if (!resolved)
        return core::Result<std::pair<core::RoomPresentationResolution,
                                      std::vector<core::editor::TypedFocusedRoomLayoutDefinition>>,
                            core::Diagnostics>::failure(std::move(resolved).error());

    const auto cursor_target = [](std::string_view name) {
        using Kind = core::compiled::CursorTargetKind;
        using System = core::compiled::CursorSystemName;
        if (name == "none")
            return core::compiled::CursorTarget{Kind::None, System::None, {}};
        static constexpr std::array<std::pair<std::string_view, System>, 12> system_names = {
            {{"default", System::Default},
             {"pointer", System::Pointer},
             {"text", System::Text},
             {"wait", System::Wait},
             {"progress", System::Progress},
             {"crosshair", System::Crosshair},
             {"move", System::Move},
             {"not-allowed", System::NotAllowed},
             {"ns-resize", System::NsResize},
             {"ew-resize", System::EwResize},
             {"nesw-resize", System::NeswResize},
             {"nwse-resize", System::NwseResize}}};
        const auto found = std::ranges::find_if(
            system_names, [&](const auto& item) { return item.first == name; });
        if (found != system_names.end())
            return core::compiled::CursorTarget{Kind::System, found->second, {}};
        return core::compiled::CursorTarget{Kind::Named, System::Default, std::string(name)};
    };
    const auto semantic_target =
        [](const core::editor::TypedFocusedRoomWorldDefinition::HotspotTarget& target)
        -> core::compiled::ResolvedHotspotTarget {
        if (target.kind == "character")
            return core::compiled::InteractionSubject{core::compiled::CharacterInteractionSubject{
                decoded_id<core::CharacterId>(target.primary_id)}};
        if (target.kind == "interactable")
            return core::compiled::InteractionSubject{
                core::compiled::InteractableInteractionSubject{
                    decoded_id<core::InteractableInstanceId>(target.primary_id)}};
        if (target.kind == "room-feature")
            return core::compiled::InteractionSubject{core::compiled::FeatureInteractionSubject{
                core::RoomFeatureRef{decoded_id<core::RoomId>(target.primary_id),
                                     decoded_id<core::FeatureId>(*target.secondary_id)}}};
        if (target.kind == "interactable-feature")
            return core::compiled::InteractionSubject{
                core::compiled::FeatureInteractionSubject{core::InteractableFeatureRef{
                    decoded_id<core::InteractableInstanceId>(target.primary_id),
                    decoded_id<core::FeatureId>(*target.secondary_id)}}};
        return core::compiled::RoomExitRef{decoded_id<core::RoomId>(target.primary_id),
                                           decoded_id<core::RoomExitId>(*target.secondary_id)};
    };
    for (const auto& hotspot : document.world.hotspots) {
        if (hotspot.target.kind == "none")
            continue;
        if (hotspot.owner_kind == "interactable") {
            const auto interactable = decoded_id<core::InteractableInstanceId>(hotspot.owner_id);
            if (std::none_of(resolved.value_if()->presentation.interactables.begin(),
                             resolved.value_if()->presentation.interactables.end(),
                             [&](const auto& value) { return value.interactable == interactable; }))
                continue;
        }
        auto eligible = compare_scalar(document.query_state, hotspot.condition, scripts,
                                       environment, provider, generation);
        if (!eligible)
            return core::Result<
                std::pair<core::RoomPresentationResolution,
                          std::vector<core::editor::TypedFocusedRoomLayoutDefinition>>,
                core::Diagnostics>::failure(std::move(eligible).error());
        std::optional<core::compiled::RoomPlacementRef> placement;
        std::optional<core::compiled::NormalizedRect> placement_bounds;
        std::int32_t owner_order = 0;
        std::optional<core::ResolvedRoomInteractableOccurrenceId> interactable_occurrence;
        if (hotspot.placement_id) {
            const auto found =
                std::ranges::find_if(document.world.placements, [&](const auto& value) {
                    return value.id == *hotspot.placement_id;
                });
            if (found != document.world.placements.end()) {
                placement = core::compiled::RoomPlacementRef{
                    decoded_id<core::RoomId>(document.room_id),
                    decoded_id<core::RoomPlacementId>(*hotspot.placement_id)};
                placement_bounds = core::compiled::NormalizedRect{
                    found->bounds.x, found->bounds.y, found->bounds.width, found->bounds.height};
                if (hotspot.owner_kind == "interactable") {
                    const auto occurrence =
                        std::ranges::find_if(document.world.interactables, [&](const auto& value) {
                            return value.interactable_id == hotspot.owner_id &&
                                   value.placement_id == *hotspot.placement_id &&
                                   hotspot.occurrence_id == value.occurrence_id;
                        });
                    if (occurrence != document.world.interactables.end()) {
                        owner_order = occurrence->order;
                        interactable_occurrence =
                            decoded_id<core::RoomInteractableEntryId>(occurrence->occurrence_id);
                    }
                }
            }
        }
        std::variant<std::monostate, core::compiled::RectHotspotShape> shape = std::monostate{};
        if (!hotspot.alpha_shape && hotspot.bounds) {
            shape = core::compiled::RectHotspotShape{
                core::compiled::NormalizedRect{hotspot.bounds->x, hotspot.bounds->y,
                                               hotspot.bounds->width, hotspot.bounds->height},
                {}};
        }
        if (hotspot.input_region)
            shape = std::get<core::compiled::RectHotspotShape>(hotspot.input_region->shape);
        resolved.value_if()->presentation.hotspots.push_back(
            {.ref = hotspot.owner_kind == "room"
                        ? core::compiled::HotspotRef{core::compiled::RoomHotspotRef{
                              decoded_id<core::RoomId>(hotspot.owner_id),
                              decoded_id<core::HotspotId>(hotspot.hotspot_id)}}
                        : core::compiled::HotspotRef{core::compiled::InteractableHotspotRef{
                              decoded_id<core::InteractableInstanceId>(hotspot.owner_id),
                              decoded_id<core::HotspotId>(hotspot.hotspot_id)}},
             .label = hotspot.label,
             .condition_eligible = *eligible.value_if(),
             .target_available = true,
             .target = semantic_target(hotspot.target),
             .shape = std::move(shape),
             .input_order = hotspot.input_order,
             .highlight = core::compiled::NoHotspotHighlight{},
             .interactable_placement = placement,
             .interactable_bounds = placement_bounds,
             .owner_plane = hotspot.owner_kind == "room" ? core::PresentationPlane::WorldBackground
                                                         : core::PresentationPlane::WorldContent,
             .owner_order = owner_order,
             .cursor = cursor_target(hotspot.cursor),
             .interactable_occurrence = interactable_occurrence});
    }

    std::vector<core::editor::TypedFocusedRoomLayoutDefinition> mounted;
    for (const auto& layout : document.layouts) {
        using Kind = core::editor::TypedFocusedRoomLayoutDefinition::MountKind;
        bool is_mounted = layout.mount_kind == Kind::GameHud;
        if (layout.mount_kind == Kind::RoomOverlay && layout.overlay_id && layout.layout_id)
            is_mounted = std::ranges::any_of(
                resolved.value_if()->presentation.overlays, [&](const auto& overlay) {
                    return overlay.overlay.text() == *layout.overlay_id &&
                           overlay.layout.text() == *layout.layout_id;
                });
        if (layout.mount_kind == Kind::RoomPlacement && layout.placement_id && layout.layout_id)
            is_mounted = std::ranges::any_of(
                resolved.value_if()->view.placements, [&](const auto& placement) {
                    return placement.placement.text() == *layout.placement_id && placement.layout &&
                           placement.layout->text() == *layout.layout_id;
                });
        if (!is_mounted)
            continue;
        mounted.push_back(layout);
    }
    return core::Result<std::pair<core::RoomPresentationResolution,
                                  std::vector<core::editor::TypedFocusedRoomLayoutDefinition>>,
                        core::Diagnostics>::success({std::move(*resolved.value_if()),
                                                     std::move(mounted)});
}

std::vector<core::PresentationMaterialTextureOverride> focused_material_textures(
    const std::vector<core::compiled::MaterialApplicationTextureOverride>& textures,
    const std::vector<core::editor::FocusedEditorManifestProjection>& resources)
{
    std::vector<core::PresentationMaterialTextureOverride> result;
    result.reserve(textures.size());
    for (const auto& texture : textures) {
        const auto found = std::ranges::find_if(resources, [&](const auto& resource) {
            return resource.asset_id && *resource.asset_id == texture.source.text();
        });
        if (found != resources.end())
            result.push_back({texture.name, found->logical_path});
    }
    return result;
}

core::Result<core::RoomPresentationVisualCatalog, core::Diagnostics>
focused_visual_catalog(const core::editor::TypedEditorRoomPreviewDocument& document,
                       const std::vector<core::editor::FocusedEditorManifestProjection>& resources)
{
    using Result = core::Result<core::RoomPresentationVisualCatalog, core::Diagnostics>;
    core::RoomPresentationVisualCatalog result;
    core::Diagnostics diagnostics;
    for (const auto& placement : document.world.placements)
        result.placements.push_back({decoded_id<core::RoomPlacementId>(placement.id),
                                     {placement.bounds.x, placement.bounds.y,
                                      placement.bounds.width, placement.bounds.height}});
    const auto append_character = [&](const std::string& character_id, const auto& visual) {
        std::optional<core::compiled::CharacterIdle> idle;
        if (visual.idle && visual.idle_id) {
            const auto kind = visual.idle->kind == "sway" ? core::compiled::CharacterIdleKind::Sway
                              : visual.idle->kind == "pulse"
                                  ? core::compiled::CharacterIdleKind::Pulse
                                  : core::compiled::CharacterIdleKind::Bob;
            idle =
                core::compiled::CharacterIdle{decoded_id<core::CharacterIdleId>(*visual.idle_id),
                                              kind, visual.idle->amplitude, visual.idle->period_ms,
                                              visual.idle->clock == "unscaled-presentation"
                                                  ? core::LayoutClockDomain::UnscaledPresentation
                                                  : core::LayoutClockDomain::Gameplay};
        }
        std::vector<core::PresentationActorLayer> layers;
        layers.reserve(visual.layers.size());
        for (const auto& layer : visual.layers)
            layers.push_back(
                {decoded_id<core::CharacterPresentationLayerId>(layer.id),
                 layer.role,
                 layer.visual ? std::optional{focused_visual(*layer.visual)} : std::nullopt,
                 layer.material_id ? std::optional{decoded_id<core::MaterialId>(*layer.material_id)}
                                   : std::nullopt,
                 layer.material_parameters,
                 focused_material_textures(layer.material_textures, resources),
                 {layer.anchor.x, layer.anchor.y},
                 {layer.offset.x, layer.offset.y},
                 layer.scale,
                 layer.visible});
        std::optional<core::PresentationActorModel> model;
        if (visual.model_3d) {
            const auto character =
                std::ranges::find_if(document.model_characters, [&](const auto& item) {
                    return item.identity.id.text() == character_id;
                });
            if (character == document.model_characters.end()) {
                diagnostics.push_back(error("editor_preview.invalid_character_catalog",
                                            "Model Character is absent from the focused catalog."));
                return;
            }
            const auto profile = std::ranges::find_if(character->profiles, [&](const auto& item) {
                return item.id.text() == visual.profile_id;
            });
            if (profile == character->profiles.end() || !profile->model) {
                diagnostics.push_back(error("editor_preview.invalid_character_catalog",
                                            "Focused Model Character Profile is missing."));
                return;
            }
            const auto asset = std::ranges::find(document.model_assets, profile->model->asset,
                                                 &core::compiled::AssetResource::id);
            if (asset == document.model_assets.end()) {
                diagnostics.push_back(error("editor_preview.invalid_character_catalog",
                                            "Focused Character Model Asset is missing."));
                return;
            }
            // Use the full compiled Idle mapping, including its Model clip.
            if (visual.idle_id) {
                const auto found = std::ranges::find_if(character->idles, [&](const auto& item) {
                    return item.id.text() == *visual.idle_id;
                });
                if (found == character->idles.end()) {
                    diagnostics.push_back(error("editor_preview.invalid_character_catalog",
                                                "Focused Model Character Idle is missing."));
                    return;
                }
                idle = *found;
            }
            auto resolved = core::resolve_focused_character_model(
                *asset, *character, *profile,
                decoded_id<core::CharacterPoseId>(visual.resolved_pose_id),
                decoded_id<core::CharacterExpressionId>(visual.expression_id),
                visual.appearance_id
                    ? std::optional{decoded_id<core::CharacterAppearanceId>(*visual.appearance_id)}
                    : std::nullopt,
                idle);
            if (!resolved) {
                auto errors = std::move(resolved).error();
                diagnostics.insert(diagnostics.end(), errors.begin(), errors.end());
                return;
            }
            model = std::move(resolved).value();
        }
        result.characters.push_back(
            {decoded_id<core::CharacterId>(character_id),
             decoded_id<core::CharacterPresentationProfileId>(visual.profile_id),
             decoded_id<core::CharacterPoseId>(visual.resolved_pose_id),
             decoded_id<core::CharacterExpressionId>(visual.expression_id),
             visual.appearance_id
                 ? std::optional{decoded_id<core::CharacterAppearanceId>(*visual.appearance_id)}
                 : std::nullopt,
             visual.idle_id ? std::optional{decoded_id<core::CharacterIdleId>(*visual.idle_id)}
                            : std::nullopt,
             std::move(layers), std::move(idle), std::move(model)});
    };
    for (const auto& character : document.world.persistent_characters)
        append_character(character.character_id, character.visual);
    for (const auto& cast : document.world.cast)
        append_character(cast.character_id, cast.visual);
    for (const auto& interactable : document.world.interactables)
        result.interactables.push_back(
            {decoded_id<core::InteractableInstanceId>(interactable.interactable_id),
             interactable.visual ? std::optional{focused_visual(*interactable.visual)}
                                 : std::nullopt,
             interactable.material_id
                 ? std::optional{core::compiled::MaterialApplication{
                       decoded_id<core::MaterialId>(*interactable.material_id),
                       interactable.material_parameters, interactable.material_textures}}
                 : std::nullopt});
    for (const auto& hotspot : document.world.hotspots) {
        const core::compiled::HotspotRef ref =
            hotspot.owner_kind == "room"
                ? core::compiled::HotspotRef{core::compiled::RoomHotspotRef{
                      decoded_id<core::RoomId>(hotspot.owner_id),
                      decoded_id<core::HotspotId>(hotspot.hotspot_id)}}
                : core::compiled::HotspotRef{core::compiled::InteractableHotspotRef{
                      decoded_id<core::InteractableInstanceId>(hotspot.owner_id),
                      decoded_id<core::HotspotId>(hotspot.hotspot_id)}};
        result.hotspots.push_back(
            {ref, hotspot.source_asset, hotspot.source_width, hotspot.source_height});
    }
    if (!diagnostics.empty())
        return Result::failure(std::move(diagnostics));
    return Result::success(std::move(result));
}

// A particle pool has no extent of its own. Its nearest bounded group limits what it can draw;
// without one, use a reference-sized area around the emitter.
std::array<Vec2, 4> emitter_framing_corners(const core::MountedStage& stage,
                                            const core::CanvasStageOutputFrame& geometry,
                                            const core::CanvasSpriteDraw& emitter,
                                            const core::compiled::ReferenceResolution& reference)
{
    const auto corners = [](const core::Mat4& matrix, const Rect& bounds) {
        const auto point = [&](float x, float y) {
            const auto p = core::transform_point(matrix, {x, y, 0});
            return Vec2{p.x, p.y};
        };
        return std::array{point(bounds.x, bounds.y), point(bounds.x + bounds.width, bounds.y),
                          point(bounds.x + bounds.width, bounds.y + bounds.height),
                          point(bounds.x, bounds.y + bounds.height)};
    };
    std::optional<core::StageOccurrenceId> occurrence = emitter.node;
    while (occurrence) {
        if (const auto group = geometry.groups.find(*occurrence);
            group != geometry.groups.end() && group->second.bounds)
            return corners(group->second.frame, *group->second.bounds);
        const auto node =
            std::ranges::find(stage.nodes, *occurrence, &core::MountedStageNode::occurrence);
        occurrence = node == stage.nodes.end() ? std::nullopt : node->parent;
    }
    const auto origin = core::transform_point(emitter.projected, {0, 0, 0});
    const float width = static_cast<float>(reference.width);
    const float height = static_cast<float>(reference.height);
    return corners(core::identity_matrix,
                   {origin.x - width / 2, origin.y - height / 2, width, height});
}

} // namespace

// The live Controller owner retains its own exact-generation audio leases.
// Neither the gameplay publication nor the Neutral focused publication owns
// these voices or their preparation interest.
class FocusedPreviewPresenter::ControllerAudio final : public RuntimeAudioAssetResolver {
public:
    ControllerAudio(AudioSystem& audio, assets::AssetManager& assets,
                    const std::map<core::AssetId, std::string>& paths)
        : m_assets(assets), m_paths(paths),
          m_voices(audio, *this, assets, "noveltea.focused.controller.sfx.",
                   [this](const assets::AudioAssetRequest& request) {
                       return m_leases.find_audio(assets::make_audio_cache_key(
                           request, m_assets.source_generation_on_owner()));
                   })
    {
        std::vector<assets::StructuredAssetRequestDescriptor> requests;
        for (const auto& [_, path] : m_paths) {
            const assets::AudioAssetRequest request{
                .path = path, .mode = AudioLoadMode::Auto, .kind = AudioClipKind::Sfx};
            requests.push_back({.request = request,
                                .cache_key = assets::make_audio_cache_key(
                                    request, m_assets.source_generation_on_owner())});
        }
        m_pending =
            std::make_unique<assets::MandatoryAssetRequestGroup>(m_assets, std::move(requests));
    }

    std::optional<std::string> resolve(const core::AssetId& asset,
                                       core::compiled::AudioPurpose) const override
    {
        const auto found = m_paths.find(asset);
        return found == m_paths.end() ? std::nullopt : std::optional{found->second};
    }

    bool ready(core::Diagnostics& diagnostics)
    {
        if (!m_pending)
            return true;
        m_pending->poll_on_owner();
        if (m_pending->state_on_owner() == assets::MandatoryAssetGroupState::Pending)
            return false;
        if (auto leases = m_pending->take_ready_leases_on_owner())
            m_leases = std::move(*leases);
        else
            diagnostics = m_pending->progress_on_owner().diagnostics;
        m_pending.reset();
        return true;
    }

    RuntimeAudioAdapter& voices() noexcept { return m_voices; }

private:
    assets::AssetManager& m_assets;
    std::map<core::AssetId, std::string> m_paths;
    std::unique_ptr<assets::MandatoryAssetRequestGroup> m_pending;
    assets::StructuredAssetLeaseSet m_leases;
    RuntimeAudioAdapter m_voices;
};

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
class FocusedPreviewPresenter::StageAudition final : public RuntimeAudioAssetResolver {
public:
    StageAudition(AudioSystem& audio, assets::AssetManager& assets, core::StageSnapshot snapshot,
                  const FocusedState& state, bool workspace, core::StageViewOverrides views)
        : m_assets(assets), m_source_generation(assets.source_generation_on_owner()),
          m_stage(std::move(snapshot)), m_workspace(workspace), m_views(std::move(views)),
          m_voices(
              audio, *this, assets, "noveltea.focused.audition.sfx.",
              [this](const assets::AudioAssetRequest& request) {
                  return m_leases.find_audio(
                      assets::make_audio_cache_key(request, m_source_generation));
              },
              "noveltea.focused.audition.")
    {
        std::set<assets::AssetCacheKey> keys;
        std::vector<assets::StructuredAssetRequestDescriptor> requests;
        const auto add = [&](assets::AudioAssetRequest request) {
            auto key = assets::make_audio_cache_key(request, m_source_generation);
            if (keys.insert(key).second)
                requests.push_back({.request = std::move(request), .cache_key = std::move(key)});
        };
        for (const auto& mount : m_stage.stages) {
            for (const auto& node : mount.nodes) {
                if (const auto* source = core::stage_audio_source(node.attachments);
                    source && source->playing) {
                    const auto resource =
                        std::ranges::find_if(state.manifest_resources, [&](const auto& entry) {
                            return entry.source_kind == "authoring-asset" &&
                                   entry.kind == "audio" && entry.asset_id == source->asset.text();
                        });
                    if (resource != state.manifest_resources.end()) {
                        m_paths.emplace(source->asset, resource->logical_path);
                        add(RuntimeAudioAdapter::audio_source_request(resource->logical_path,
                                                                      source->purpose));
                    }
                }
                if (const auto video = core::audible_stage_video(node.attachments)) {
                    const auto& id = video->video->video;
                    const auto prepared = std::ranges::find(state.world_catalog.prepared_videos, id,
                                                            &core::PreparedVideo::asset);
                    if (prepared != state.world_catalog.prepared_videos.end() &&
                        prepared->cinematic_audio) {
                        const auto& track = *prepared->cinematic_audio;
                        const auto path = "project:/" + track.path;
                        m_soundtracks.emplace(
                            id, RuntimeVideoSoundtrack{
                                    .path = path,
                                    .duration_ms = track.duration_ms,
                                    .picture_ms =
                                        core::prepared_video_duration_ms(*prepared).value_or(0)});
                        add(RuntimeAudioAdapter::video_soundtrack_request(path));
                    }
                }
            }
        }
        m_pending =
            std::make_unique<assets::MandatoryAssetRequestGroup>(m_assets, std::move(requests));
    }

    std::optional<std::string> resolve(const core::AssetId& asset,
                                       core::compiled::AudioPurpose) const override
    {
        const auto found = m_paths.find(asset);
        return found == m_paths.end() ? std::nullopt : std::optional{found->second};
    }

    std::optional<RuntimeVideoSoundtrack>
    video_soundtrack(const core::AssetId& asset) const override
    {
        const auto found = m_soundtracks.find(asset);
        return found == m_soundtracks.end() ? std::nullopt : std::optional{found->second};
    }

    bool request(core::editor::FocusedAudioAction action, core::StageOccurrenceId occurrence)
    {
        const bool enabled = std::ranges::any_of(m_stage.stages, [&](const auto& stage) {
            return std::ranges::any_of(stage.nodes, [&](const auto& node) {
                const auto* source = core::stage_audio_source(node.attachments);
                return node.occurrence == occurrence && source && source->playing;
            });
        });
        if (!enabled)
            return false;
        if (action == core::editor::FocusedAudioAction::Trigger)
            m_triggers.insert(occurrence);
        else
            m_restarts.insert(occurrence);
        return true;
    }

    bool present(core::StageAcousticFrame frame, const core::RuntimeClockUpdate& clock,
                 core::Diagnostics& diagnostics)
    {
        if (m_assets.source_generation_on_owner() != m_source_generation)
            return false;
        if (!m_workspace) {
            for (auto& mount : frame.mounts)
                mount.view.reset();
            frame = core::refresh_stage_acoustics(frame, frame.snapshot);
        } else {
            for (auto& mount : frame.mounts) {
                if (!mount.view)
                    continue;
                const auto view = m_views.find(mount.view->camera);
                if (view == m_views.end())
                    continue;
                mount.view->projection = view->second.projection;
                mount.view->camera_world = view->second.world;
                const auto stage =
                    std::ranges::find(frame.snapshot->stages, mount.key, &core::MountedStage::key);
                if (stage != frame.snapshot->stages.end())
                    core::elect_stage_listener(*stage, frame.reference_size, mount);
            }
        }
        if (m_pending) {
            m_pending->poll_on_owner();
            if (m_pending->state_on_owner() == assets::MandatoryAssetGroupState::Pending)
                return true;
            auto leases = m_pending->take_ready_leases_on_owner();
            if (!leases) {
                diagnostics = m_pending->progress_on_owner().diagnostics;
                return false;
            }
            m_leases = std::move(*leases);
            m_pending.reset();
            m_voices.present_acoustics(frame, std::nullopt);
            auto prepared = m_voices.prepare_desired({}, {}, false, {}, false, &m_stage);
            if (!prepared) {
                diagnostics = std::move(prepared).error();
                return false;
            }
            auto committed = m_voices.commit_prepared_desired();
            if (!committed) {
                diagnostics = std::move(committed).error();
                return false;
            }
        }
        m_voices.set_gameplay_paused(clock.gameplay_paused);
        m_voices.present_acoustics(std::move(frame), std::nullopt);
        for (const auto& occurrence : m_triggers)
            m_voices.trigger_audio_source(occurrence);
        for (const auto& occurrence : m_restarts)
            m_voices.restart_audio_interval(occurrence);
        m_triggers.clear();
        m_restarts.clear();
        m_voices.advance_audio_sources(clock.gameplay_delta, clock.unscaled_presentation_delta);
        diagnostics = m_voices.take_async_diagnostics(false);
        return true;
    }

    const core::StageAcousticFrame* acoustics() const noexcept
    {
        return m_voices.audition_acoustics().snapshot ? &m_voices.audition_acoustics() : nullptr;
    }

    std::string_view playback_state(core::StageOccurrenceId node, bool video) const
    {
        return m_pending ? "Preparing audio" : m_voices.audition_playback_state(node, video);
    }

private:
    assets::AssetManager& m_assets;
    assets::AssetSourceGeneration m_source_generation;
    core::StageSnapshot m_stage;
    bool m_workspace;
    core::StageViewOverrides m_views;
    std::map<core::AssetId, std::string> m_paths;
    std::map<core::AssetId, RuntimeVideoSoundtrack> m_soundtracks;
    std::set<core::StageOccurrenceId> m_triggers;
    std::set<core::StageOccurrenceId> m_restarts;
    std::unique_ptr<assets::MandatoryAssetRequestGroup> m_pending;
    assets::StructuredAssetLeaseSet m_leases;
    RuntimeAudioAdapter m_voices;
};
#endif

FocusedPreviewPresenter::FocusedPreviewPresenter(Dependencies dependencies) noexcept
    : m_dependencies(std::move(dependencies)),
      m_publication_scope(m_dependencies.assets, assets::AssetLeaseLookupScope::FocusedPreview),
      m_passive_input(*this), m_controller_outputs(m_dependencies.stage)
{
}

FocusedPreviewPresenter::~FocusedPreviewPresenter() { clear(); }

bool FocusedPreviewPresenter::dispatch_layout_event(core::MountedLayoutOwner owner,
                                                    const std::function<bool()>& dispatch)
{
    if (m_committed.static_only || owner != core::MountedLayoutOwner::Gameplay || !dispatch ||
        !m_committed.query_provider || !m_committed.script_environment)
        return false;
    const auto generation =
        runtime::CapabilityGeneration::from_number(m_committed.owner.apply_sequence);
    if (!generation)
        return false;
    runtime::RuntimeCapabilityIssuer issuer(*m_committed.query_provider, *generation);
    auto capabilities = issuer.issue(runtime::RuntimeCapabilityProfile::GameplayLayoutEvent);
    if (!capabilities)
        return false;
    auto activation = m_dependencies.scripts.activate_environment(m_committed.script_environment);
    if (!activation)
        return false;
    m_dependencies.scripts.replace_runtime_capabilities(*capabilities);
    const bool consumed = dispatch();
    m_dependencies.scripts.clear_runtime_capabilities();
    return consumed;
}

bool FocusedPreviewPresenter::submit_focused_preview_input(const core::RuntimeInputMessage& input)
{
    return !m_committed.static_only &&
           (m_committed.owner.kind == FocusedContentKind::Layout ||
            m_committed.owner.kind == FocusedContentKind::Stage) &&
           m_dependencies.layouts.submit_focused_preview_input(input);
}

void FocusedPreviewPresenter::route_captured_runtime_input(core::RuntimeInputMessage input)
{
    (void)m_passive_input.submit_gameplay_input(std::move(input));
}

void FocusedPreviewPresenter::clear() noexcept
{
    m_simulation_transport = {};
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    stop_audio_audition();
#endif
    reset_controller_preview();
    supersede_candidate();
    m_dependencies.layouts.clear_focused_preview();
    m_dependencies.stage.reset();
    if (m_dependencies.world_presentation_changed)
        m_dependencies.world_presentation_changed();
    m_dependencies.world_resources.clear();
    if (m_dependencies.clear_cursor_resources)
        m_dependencies.clear_cursor_resources();
    m_publication_scope.clear_on_owner();
    release_state(m_committed);
    release_state(m_rollback);
    m_project_instance_id.clear();
    m_latest_apply_sequence = 0;
    m_resource_generation = 0;
}

void FocusedPreviewPresenter::release_state(FocusedState& state) noexcept
{
    if (state.query_provider)
        state.query_provider->close();
    if (state.script_environment)
        m_dependencies.scripts.destroy_environment(state.script_environment);
    state = {};
}

void FocusedPreviewPresenter::supersede_candidate(
    std::unique_ptr<assets::MandatoryAssetRequestGroup>* handoff)
{
    if (m_non_room_candidate) {
        if (handoff)
            *handoff = std::move(m_non_room_candidate->asset_group);
        else
            m_non_room_candidate->asset_group->cancel_on_owner();
        m_dependencies.complete(m_non_room_candidate->request, "superseded", {});
        m_non_room_candidate.reset();
    }
    if (!m_candidate)
        return;
    if (handoff)
        *handoff = std::move(m_candidate->asset_group);
    else
        m_candidate->asset_group->cancel_on_owner();
    if (m_candidate->transaction)
        m_dependencies.layouts.rollback_focused_preview();
    release_state(m_candidate->state);
    m_dependencies.complete(m_candidate->request, "superseded", {});
    m_candidate.reset();
}

core::Result<std::vector<assets::StructuredAssetRequestDescriptor>, core::Diagnostics>
FocusedPreviewPresenter::build_asset_requests(
    const core::editor::FocusedEditorDocumentRequest& request,
    const ShaderMaterialProject& materials, assets::AssetSourceGeneration generation,
    const FocusedState* room)
{
    std::vector<assets::StructuredAssetRequestDescriptor> result;
    std::optional<std::string> active_shader_variant;
    for (const auto& resource : request.resources) {
        if (resource.source_kind == "shader-compiled-output" && resource.shader_variant) {
            const auto variant = std::string(shader_variant_name(*resource.shader_variant));
            if (active_shader_variant && *active_shader_variant != variant) {
                return core::Result<std::vector<assets::StructuredAssetRequestDescriptor>,
                                    core::Diagnostics>::
                    failure(
                        {error("editor_preview.shader_variant_conflict",
                               "Focused resources contain more than one active Shader variant")});
            }
            active_shader_variant = std::move(variant);
        }
        if (resource.source_kind != "authoring-asset")
            continue;
        const auto& path = resource.logical_path;
        if (resource.kind == "image") {
            const assets::TextureAssetRequest typed{
                .path = path,
                .sampler = resource.sampling == "nearest" ? MaterialTextureSampler::ClampNearest
                                                          : MaterialTextureSampler::ClampLinear,
                .retain_alpha_coverage = resource.retain_alpha_coverage};
            result.push_back(
                {.request = typed, .cache_key = assets::make_texture_cache_key(typed, generation)});
            if (resource.retain_region_mask_coverage) {
                auto mask = typed;
                mask.retain_alpha_coverage = false;
                mask.retain_region_mask_coverage = true;
                result.push_back({.request = mask,
                                  .cache_key = assets::make_texture_cache_key(mask, generation)});
            }
        } else if (resource.kind == "model") {
            const assets::ModelAssetRequest typed{.path = path};
            result.push_back(
                {.request = typed, .cache_key = assets::make_model_cache_key(typed, generation)});
        } else if (resource.kind == "font") {
            const assets::FontAssetRequest typed{
                .alias = resource.asset_id.value_or(resource.resource_id),
                .source_path = resource.logical_path};
            result.push_back(
                {.request = typed, .cache_key = assets::make_font_cache_key(typed, generation)});
        }
    }
    if (room && room->snapshot && room->snapshot->stages) {
        core::Diagnostics errors;
        const auto append_material_textures = [&](const core::MaterialId& id,
                                                  const auto& textures) {
            const auto* material = find_material(materials, MaterialId(id.text()));
            if (!material)
                return;
            for (const auto& override : textures) {
                const auto image = std::ranges::find_if(request.resources, [&](const auto& entry) {
                    return entry.kind == "image" && entry.asset_id == override.source.text();
                });
                if (image == request.resources.end())
                    continue;
                const auto typed = assets::material_texture_override_request(
                    *material, override.name, image->logical_path,
                    image->sampling == "nearest" ? MaterialTextureSampler::ClampNearest
                                                 : MaterialTextureSampler::ClampLinear);
                result.push_back({.request = typed,
                                  .cache_key = assets::make_texture_cache_key(typed, generation)});
            }
        };
        const auto append_application =
            [&](const std::optional<core::compiled::MaterialApplication>& application) {
                if (application)
                    append_material_textures(application->material, application->textures);
            };
        for (const auto& output : room->snapshot->stages->outputs)
            for (const auto& pass : output.postprocess)
                append_material_textures(pass.material, pass.textures);
        for (const auto& stage : room->snapshot->stages->stages)
            for (const auto& node : stage.nodes) {
                append_application(node.flatten_material);
                for (const auto& attachment : node.attachments) {
                    if (const auto* visual = std::get_if<core::Visual>(&attachment)) {
                        append_application(visual->material);
                        for (const auto& track : visual->tracks)
                            for (const auto& frame : track.frames)
                                append_application(frame.material);
                    } else if (const auto* mesh = std::get_if<core::Mesh>(&attachment)) {
                        append_application(mesh->material);
                    } else if (const auto* layout = std::get_if<core::LayoutSurface>(&attachment)) {
                        append_application(layout->material);
                    } else if (const auto* emitter =
                                   std::get_if<core::ParticleEmitter>(&attachment)) {
                        append_application(emitter->process_material);
                        append_application(emitter->draw_material);
                    } else if (const auto* model = std::get_if<core::Model>(&attachment)) {
                        for (const auto& [_, override] : model->material_overrides)
                            append_application(override.application);
                    } else if (const auto* region = std::get_if<core::InputRegion>(&attachment)) {
                        if (const auto* highlight =
                                std::get_if<core::compiled::MaterialHotspotHighlight>(
                                    &region->highlight))
                            append_material_textures(highlight->material,
                                                     highlight->material_textures);
                    }
                }
            }
        if (const auto& fonts = room->world_catalog.text_fonts) {
            for (const auto& [_, style] : fonts->config.locale_styles)
                append_application(style.material);
            for (const auto& [_, styles] : fonts->config.named_styles)
                for (const auto& [name, style] : styles)
                    append_application(style.material);
        }
        const auto images =
            [&](const core::AssetId& id) -> std::optional<assets::TextureAssetRequest> {
            for (const auto& entry : request.resources)
                if (entry.kind == "image" && entry.asset_id == id.text())
                    return assets::TextureAssetRequest{
                        .path = entry.logical_path,
                        .sampler = entry.sampling == "nearest"
                                       ? MaterialTextureSampler::ClampNearest
                                       : MaterialTextureSampler::ClampLinear};
            return std::nullopt;
        };
        assets::collect_model_demands(result, *room->snapshot->stages, images, errors);
        if (room->controllers && room->controllers->catalog.graph) {
            const auto& catalog = room->controllers->catalog;
            assets::collect_controller_model_demands(
                result, *room->snapshot->stages, *catalog.graph,
                [&](const core::AssetId& id) -> const core::compiled::AssetResource* {
                    const auto found =
                        std::ranges::find(catalog.assets, id, &core::compiled::AssetResource::id);
                    return found == catalog.assets.end() ? nullptr : &*found;
                },
                images, errors);
        }
        if (!errors.empty())
            return core::Result<std::vector<assets::StructuredAssetRequestDescriptor>,
                                core::Diagnostics>::failure(std::move(errors));
        std::set<core::InputRegionMaskDependency> masks;
        for (const auto& stage : room->snapshot->stages->stages)
            for (const auto& node : stage.nodes)
                for (const auto& attachment : node.attachments)
                    if (const auto* region = std::get_if<core::InputRegion>(&attachment)) {
                        if (const auto mask = region->highlight_mask()) {
                            masks.insert(*mask);
                        } else if (region->has_highlight() && region->sample_visual_alpha) {
                            const auto owner =
                                core::input_region_highlight_owner(*region, node.attachments);
                            const auto source =
                                owner
                                    ? core::input_region_highlight_source(node.attachments[*owner])
                                    : std::nullopt;
                            if (!source)
                                continue;
                            const auto add = [&](const core::AssetId& asset) {
                                masks.insert({asset,
                                              {core::InputMaskMode::Alpha, region->alpha_threshold,
                                               std::nullopt}});
                            };
                            if (const auto* image =
                                    std::get_if<core::compiled::ImageVisual>(&*source))
                                add(image->image);
                            else if (const auto* selected =
                                         std::get_if<core::compiled::AnimationVisual>(&*source)) {
                                const auto& selection = *selected;
                                const auto animation = std::ranges::find(
                                    room->world_catalog.animations, selection.animation,
                                    &core::compiled::AnimationResource::id);
                                if (animation != room->world_catalog.animations.end()) {
                                    for (const auto& motion : animation->motions)
                                        for (const auto& frame : motion.frames)
                                            add(frame.image);
                                }
                            }
                        }
                    }
        for (const auto& mask : masks) {
            const auto image = std::ranges::find_if(request.resources, [&](const auto& entry) {
                return entry.source_kind == "authoring-asset" && entry.kind == "image" &&
                       entry.asset_id == mask.asset.text();
            });
            if (image == request.resources.end())
                return core::Result<std::vector<assets::StructuredAssetRequestDescriptor>,
                                    core::Diagnostics>::
                    failure({error("editor_preview.manifest_asset_missing",
                                   "Region highlight mask is outside the candidate manifest: " +
                                       mask.asset.text())});
            const assets::TextureAssetRequest typed{.path = image->logical_path,
                                                    .sampler = MaterialTextureSampler::ClampNearest,
                                                    .region_highlight = mask.selection};
            result.push_back(
                {.request = typed, .cache_key = assets::make_texture_cache_key(typed, generation)});
        }
    }
    // Stage Text resolves family aliases (including their configured faces),
    // rather than the individual font asset IDs in the resource manifest.
    if (request.static_only && room && room->snapshot && room->snapshot->stages) {
        for (const auto& family : m_dependencies.assets.font_config().families) {
            const auto admitted = [&](const FontDesc& face) {
                return std::ranges::any_of(request.resources, [&](const auto& resource) {
                    return resource.kind == "font" && resource.source_kind == "authoring-asset" &&
                           std::filesystem::path(resource.logical_path) == face.asset_path;
                });
            };
            if (!admitted(family.regular) || (family.bold && !admitted(*family.bold)) ||
                (family.italic && !admitted(*family.italic)) ||
                (family.bold_italic && !admitted(*family.bold_italic)))
                continue;
            const assets::FontAssetRequest typed{.alias = family.alias,
                                                 .source_path = std::nullopt};
            result.push_back(
                {.request = typed, .cache_key = assets::make_font_cache_key(typed, generation)});
        }
    }
    if (room && room->world_catalog.text_fonts)
        for (const auto& [_, typed] : room->world_catalog.text_fonts->requests)
            result.push_back(
                {.request = typed, .cache_key = assets::make_font_cache_key(typed, generation)});
    // Subjects using only built-in shader programs do not carry a
    // project-compiled shader resource from which to infer the variant.
    if (!active_shader_variant && m_dependencies.active_shader_variant) {
        const auto variant = m_dependencies.active_shader_variant();
        if (!variant.empty())
            active_shader_variant = std::string(variant);
    }
    if (room && room->snapshot) {
        const auto add_visual = [&](const std::optional<core::compiled::Visual>& visual) {
            if (!visual)
                return;
            if (const auto* video = std::get_if<core::compiled::VideoVisual>(&*visual)) {
                auto asset = video->video;
                if (const auto mapped =
                        room->world_catalog.resolved_video_assets.find(asset.text());
                    mapped != room->world_catalog.resolved_video_assets.end())
                    asset = mapped->second;
                const auto prepared =
                    std::ranges::find_if(room->world_catalog.prepared_videos,
                                         [&](const auto& value) { return value.asset == asset; });
                if (prepared == room->world_catalog.prepared_videos.end())
                    return;
                const auto resolved = core::resolve_direct_video_motion(*prepared, *video);
                if (!resolved || resolved->frames.empty())
                    return;
                const auto duration = core::prepared_video_duration_ms(*resolved);
                if (!duration)
                    return;
                const auto phase = room->sample_time_ms && video->autoplay
                                       ? core::raster_motion_phase(
                                             video->policy(), *duration, std::nullopt, 0,
                                             std::chrono::milliseconds(*room->sample_time_ms))
                                       : 0;
                const auto typed = assets::prepared_video_texture_request(
                    *resolved,
                    core::prepared_video_frame_at(*resolved, static_cast<std::uint64_t>(phase)));
                result.push_back({.request = typed,
                                  .cache_key = assets::make_texture_cache_key(typed, generation)});
                return;
            }
            const auto* selected = std::get_if<core::compiled::AnimationVisual>(&*visual);
            if (!selected)
                return;
            const auto animation =
                std::ranges::find_if(room->world_catalog.animations, [&](const auto& value) {
                    return value.id == selected->animation;
                });
            if (animation == room->world_catalog.animations.end())
                return;
            const auto motion_id = selected->motion.value_or(animation->default_motion);
            const auto motion = std::ranges::find_if(
                animation->motions, [&](const auto& value) { return value.id == motion_id; });
            if (motion == animation->motions.end() ||
                motion->kind != core::compiled::AnimationMotionKind::Video || !motion->video)
                return;
            core::AssetId video_asset = *motion->video;
            if (const auto mapped =
                    room->world_catalog.resolved_video_assets.find(video_asset.text());
                mapped != room->world_catalog.resolved_video_assets.end())
                video_asset = mapped->second;
            const auto prepared =
                std::ranges::find_if(room->world_catalog.prepared_videos,
                                     [&](const auto& value) { return value.asset == video_asset; });
            if (prepared == room->world_catalog.prepared_videos.end())
                return;
            const auto resolved = core::resolve_prepared_video_motion(
                *prepared, motion->source_range, motion->frame_sampling);
            if (!resolved || resolved->frames.empty())
                return;
            const auto policy = selected->playback.value_or(core::MotionPlaybackPolicy{});
            const auto duration = core::prepared_video_duration_ms(*resolved);
            const auto initial = core::compiled::motion_initial_time(*motion, policy, duration);
            if (!initial || !duration)
                return;
            const auto phase =
                room->sample_time_ms
                    ? core::raster_motion_phase(
                          policy, *duration,
                          core::compiled::motion_loop_times(*motion, policy, duration), *initial,
                          std::chrono::milliseconds(*room->sample_time_ms))
                    : static_cast<long double>(*initial);
            const auto typed = assets::prepared_video_texture_request(
                *resolved,
                core::prepared_video_frame_at(*resolved, static_cast<std::uint64_t>(phase)));
            result.push_back(
                {.request = typed, .cache_key = assets::make_texture_cache_key(typed, generation)});
        };
        if (room->snapshot->stages)
            for (const auto& stage : room->snapshot->stages->stages)
                for (const auto& node : stage.nodes)
                    for (const auto& attachment : node.attachments)
                        if (const auto* visual = std::get_if<core::Visual>(&attachment))
                            add_visual(visual->source);
    }
    std::unordered_set<std::string> shader_program_keys;
    for (const auto& material : materials.materials) {
        const assets::MaterialAssetRequest typed{.id = material.id.string()};
        result.push_back(
            {.request = typed, .cache_key = assets::make_material_cache_key(typed, generation)});
        for (const auto& assignment : material.textures) {
            if (assignment.source.empty())
                continue;
            const auto texture = assets::material_texture_request(
                material.role, assignment.sampler, assignment.source, assignment.filtering,
                assignment.color_space);
            result.push_back({.request = texture,
                              .cache_key = assets::make_texture_cache_key(texture, generation)});
        }
        if (!active_shader_variant) {
            return core::Result<std::vector<assets::StructuredAssetRequestDescriptor>,
                                core::Diagnostics>::
                failure({error("editor_preview.shader_variant_missing",
                               "Focused materials require an active compiled Shader variant")});
        }
        const auto resolved =
            resolve_material_shader_program(materials, material.id, *active_shader_variant);
        if (!resolved.program) {
            return core::Result<
                std::vector<assets::StructuredAssetRequestDescriptor>,
                core::Diagnostics>::failure({error("editor_preview.shader_program_unresolved",
                                                   "Focused Material '" + material.id.string() +
                                                       "' has no resolvable program for variant '" +
                                                       *active_shader_variant + "'")});
        }
        const assets::ShaderProgramAssetRequest program{.resolution = *resolved.program};
        const auto key = assets::make_shader_program_cache_key(program, generation);
        if (shader_program_keys.insert(key.stable_identity).second)
            result.push_back({.request = program, .cache_key = key});
    }
    return core::Result<std::vector<assets::StructuredAssetRequestDescriptor>,
                        core::Diagnostics>::success(std::move(result));
}

core::Result<void, core::Diagnostics> append_focused_prepared_videos(
    WorldPresentationResourceCatalog& catalog,
    const std::vector<core::editor::TypedEditorStagePreviewDocument::PreparedVideo>& videos,
    const core::editor::FocusedEditorDocumentRequest& request)
{
    using Result = core::Result<void, core::Diagnostics>;
    for (const auto& entry : videos) {
        const auto stream = std::ranges::find_if(request.resources, [&](const auto& value) {
            return value.source_kind == "prepared-media" && value.asset_id == entry.stream_asset_id;
        });
        if (stream == request.resources.end() || stream->kind != "video" || !stream->width ||
            !stream->height || *stream->width != entry.width || *stream->height != entry.height ||
            !stream->logical_path.starts_with("project:/"))
            return Result::failure(
                {error("editor_preview.prepared_video_missing",
                       "Focused video requires its prepared encoded stream and extent.")});
        std::optional<core::PreparedVideoAlpha> alpha_webp;
        if (entry.alpha) {
            const auto alpha = std::ranges::find_if(request.resources, [&](const auto& value) {
                return value.source_kind == "prepared-media" &&
                       value.asset_id == entry.alpha->asset_id;
            });
            if (alpha == request.resources.end() || alpha->kind != "video-alpha" || !alpha->width ||
                !alpha->height || *alpha->width != entry.alpha->width ||
                *alpha->height != entry.alpha->height ||
                !alpha->logical_path.starts_with("project:/") ||
                !alpha->logical_path.ends_with("/alpha.webp"))
                return Result::failure(
                    {error("editor_preview.prepared_video_alpha_invalid",
                           "Focused video alpha must use the matching private lossless WebP "
                           "sidecar and extent.")});
            alpha_webp =
                core::PreparedVideoAlpha{entry.alpha->content_hash, alpha->logical_path.substr(9),
                                         entry.alpha->width, entry.alpha->height};
        }
        std::optional<core::PreparedVideoAlpha> mask_alpha_webp;
        if (entry.mask_alpha) {
            const auto mask = std::ranges::find_if(request.resources, [&](const auto& value) {
                return value.source_kind == "prepared-media" &&
                       value.asset_id == entry.mask_alpha->asset_id;
            });
            if (mask == request.resources.end() || mask->kind != "video-alpha" || !mask->width ||
                !mask->height || *mask->width != entry.mask_alpha->width ||
                *mask->height != entry.mask_alpha->height ||
                !mask->logical_path.starts_with("project:/") ||
                !mask->logical_path.ends_with("/alpha.webp"))
                return Result::failure(
                    {error("editor_preview.prepared_video_alpha_invalid",
                           "Focused video mask alpha must use the matching private lossless WebP "
                           "sidecar and extent.")});
            mask_alpha_webp = core::PreparedVideoAlpha{
                entry.mask_alpha->content_hash, mask->logical_path.substr(9),
                entry.mask_alpha->width, entry.mask_alpha->height};
        }
        std::optional<core::PreparedVideoAudio> audio;
        if (entry.audio) {
            const auto resource = std::ranges::find_if(request.resources, [&](const auto& value) {
                return value.source_kind == "prepared-media" && value.kind == "audio" &&
                       value.asset_id == entry.audio->asset_id &&
                       value.content_hash == "sha256:" + entry.audio->content_hash;
            });
            if (resource == request.resources.end())
                return Result::failure(
                    {error("editor_preview.prepared_video_audio_missing",
                           "Focused video soundtrack is outside the focused manifest.")});
            audio = {entry.audio->content_hash, resource->logical_path.substr(9),
                     entry.audio->duration_ms};
        }
        catalog.prepared_videos.push_back(core::PreparedVideo{
            .asset = entry.asset,
            .content_hash = entry.content_hash,
            .browser_video = {stream->logical_path.substr(9), entry.width, entry.height},
            .samples = entry.samples,
            .alpha_webp = std::move(alpha_webp),
            .mask_alpha_webp = std::move(mask_alpha_webp),
            .cinematic_audio = std::move(audio),
            .no_source_audio = entry.no_source_audio});
    }
    return Result::success();
}

core::Result<void, core::Diagnostics>
append_focused_animation(WorldPresentationResourceCatalog& catalog,
                         core::compiled::AnimationResource resource,
                         const core::editor::FocusedEditorDocumentRequest& request)
{
    using Result = core::Result<void, core::Diagnostics>;
    for (auto& compiled_motion : resource.motions) {
        if (compiled_motion.kind == core::compiled::AnimationMotionKind::Video) {
            if (!compiled_motion.video ||
                std::ranges::none_of(catalog.prepared_videos, [&](const auto& value) {
                    return value.asset == *compiled_motion.video;
                }))
                return Result::failure(
                    {error("editor_preview.prepared_video_missing",
                           "Focused Animation video requires private prepared media.")});
            continue;
        }
        auto source_frames = std::move(compiled_motion.frames);
        compiled_motion.frames.clear();
        std::optional<core::AssetId> video_asset_id;
        std::optional<core::PreparedBrowserVideo> browser_video;
        std::optional<core::PreparedVideoAlpha> alpha_webp;
        std::string content_hash;
        std::vector<core::PreparedVideoSample> samples;
        for (const auto& frame : source_frames) {
            const auto prepared = std::ranges::find_if(request.resources, [&](const auto& value) {
                return value.source_kind == "prepared-media" &&
                       value.asset_id == frame.image.text();
            });
            if (prepared == request.resources.end()) {
                compiled_motion.frames.push_back({frame.image, frame.duration_ms});
            } else {
                if (prepared->kind != "video" || !prepared->width || !prepared->height ||
                    *prepared->width == 0 || *prepared->width > 8192 || *prepared->height == 0 ||
                    *prepared->height > 8192)
                    return Result::failure(
                        {error("editor_preview.prepared_video_missing",
                               "Focused video requires its prepared encoded stream and extent.")});
                const core::PreparedBrowserVideo video{
                    prepared->logical_path.substr(9), static_cast<std::uint16_t>(*prepared->width),
                    static_cast<std::uint16_t>(*prepared->height)};
                if (browser_video &&
                    (browser_video->path != video.path || browser_video->width != video.width ||
                     browser_video->height != video.height))
                    return Result::failure(
                        {error("editor_preview.mixed_video_streams",
                               "A focused motion must sample one prepared encoded stream.")});
                browser_video = video;
                video_asset_id = frame.image;
                content_hash = prepared->content_hash;
                if (frame.image.text().ends_with("-stream")) {
                    const auto alpha_id =
                        frame.image.text().substr(0, frame.image.text().size() - 7) + "-alpha";
                    const auto alpha =
                        std::ranges::find_if(request.resources, [&](const auto& value) {
                            return value.source_kind == "prepared-media" &&
                                   value.asset_id == alpha_id;
                        });
                    if (alpha != request.resources.end()) {
                        const auto prefix = video.path.substr(0, video.path.rfind('/') + 1);
                        if (alpha->kind != "video-alpha" || !alpha->width || !alpha->height ||
                            *alpha->width != video.width || *alpha->height != video.height ||
                            !alpha->logical_path.starts_with("project:/" + prefix) ||
                            !alpha->logical_path.ends_with("/alpha.webp"))
                            return Result::failure(
                                {error("editor_preview.prepared_video_alpha_invalid",
                                       "Focused video alpha must use the matching private "
                                       "lossless WebP sidecar and extent.")});
                        const auto alpha_path = alpha->logical_path.substr(9);
                        if (alpha_webp && alpha_webp->path != alpha_path)
                            return Result::failure(
                                {error("editor_preview.mixed_video_alpha",
                                       "A focused video motion must use one alpha sidecar.")});
                        alpha_webp = core::PreparedVideoAlpha{alpha->content_hash, alpha_path,
                                                              video.width, video.height};
                    }
                }
                samples.push_back({frame.duration_ms});
            }
        }
        if (!samples.empty()) {
            if (!compiled_motion.frames.empty())
                return Result::failure(
                    {error("editor_preview.mixed_video_frames",
                           "A prepared video motion cannot mix authored and private frames.")});
            compiled_motion.kind = core::compiled::AnimationMotionKind::Video;
            compiled_motion.video = video_asset_id;
            if (std::ranges::none_of(catalog.prepared_videos, [&](const auto& value) {
                    return value.asset == *video_asset_id;
                }))
                catalog.prepared_videos.push_back(
                    core::PreparedVideo{.asset = *video_asset_id,
                                        .content_hash = std::move(content_hash),
                                        .browser_video = *browser_video,
                                        .samples = std::move(samples),
                                        .alpha_webp = std::move(alpha_webp)});
        }
    }
    catalog.animations.push_back(std::move(resource));
    return Result::success();
}

core::Result<std::unique_ptr<FocusedPreviewPresenter::FocusedState>, core::Diagnostics>
FocusedPreviewPresenter::prepare_room_state(
    const core::editor::FocusedEditorDocumentRequest& request,
    const core::editor::TypedEditorRoomPreviewDocument& document,
    std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& mounted_layouts)
{
    using Result = core::Result<std::unique_ptr<FocusedState>, core::Diagnostics>;
    if (document.static_project) {
        if (!request.static_only || !document.spatial || document.room_id != request.record_id)
            return Result::failure({error("editor_preview.static_room_context",
                                          "Static Room authority requires an isolated worker.")});
        const auto room = decoded_id<core::RoomId>(document.room_id);
        const auto generation = runtime::CapabilityGeneration::from_number(request.apply_sequence);
        if (!generation)
            return Result::failure({error("editor_preview.focused_generation_invalid",
                                          "Invalid static Room generation.")});
        auto execution = std::make_shared<StaticRoomExecution>();
        execution->project = document.static_project;
        const auto& project = *execution->project;
        auto modules = m_dependencies.scripts.prepare_project_modules(project);
        if (!modules)
            return Result::failure(script_error(modules.error()));
        auto bootstrap = m_dependencies.scripts.run_project_bootstrap();
        if (!bootstrap)
            return Result::failure(script_error(bootstrap.error()));
        auto hooks = m_dependencies.scripts.freeze_project_hooks();
        if (!hooks)
            return Result::failure(script_error(hooks.error()));
        auto created = runtime::RuntimeExecutor::create(project, m_dependencies.scripts,
                                                        execution->model, *generation);
        if (!created)
            return Result::failure(std::move(created).error());
        execution->executor = std::move(created).value();
        auto& executor = *execution->executor;
        const core::RoomVisitContext visit{
            room, std::nullopt, std::nullopt, core::RoomEntryCause::DirectedRoomChange, 1, 1};
        auto resolved =
            executor.resolve_room_snapshot(visit, project.localization().default_locale);
        if (!resolved)
            return Result::failure(std::move(resolved).error());
        auto draft = core::RoomLoweringDraftBuilder::prepare(
            project, resolved.value(),
            core::build_room_presentation_visual_catalog(project, executor.world(),
                                                         resolved.value()));
        if (!draft)
            return Result::failure(std::move(draft).error());
        const auto* definition = executor.world().resolved_configuration(room);
        const core::SpatialDefinitions empty;
        const auto& authored = project.spatial() ? *project.spatial() : empty;
        const core::PresentationOwner owner =
            core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)};
        auto stage_cast =
            core::build_stage_cast_visuals(project, executor.world(), executor.state(), owner,
                                           resolved.value().presentation.stage_drafts);
        if (!stage_cast)
            return Result::failure(std::move(stage_cast).error());
        const core::RoomStageSource source{owner,
                                           room,
                                           definition,
                                           draft.value(),
                                           resolved.value().presentation.overlays,
                                           {},
                                           true,
                                           nullptr,
                                           nullptr,
                                           std::nullopt,
                                           resolved.value().presentation.stage_drafts,
                                           nullptr,
                                           {},
                                           {},
                                           resolved.value().presentation.subject_reachability,
                                           resolved.value().presentation.stage_region_targets,
                                           stage_cast.value()};
        auto projected =
            core::RoomStageProjection::prepare(m_committed.occurrences, project, executor.world(),
                                               executor.state(), {source}, authored);
        if (!projected)
            return Result::failure(std::move(projected).error());
        projected.value().bind_output_passes([&](core::StageOutputPassSnapshot& pass) {
            core::bind_output_pass_properties(project, executor.state(), pass);
        });
        auto prepared = prepare_stage_state(request, *document.spatial, mounted_layouts, room,
                                            std::move(projected).value());
        if (!prepared)
            return prepared;
        auto& state = *prepared.value();
        state.owner.room_adapter = true;
        state.room_resolution = std::move(resolved).value();
        state.static_gameplay_values.mode = "room";
        state.static_gameplay_values.room = state.room_resolution->view;
        const auto append_layout =
            [&](const core::LayoutId& id, std::string instance,
                core::editor::TypedFocusedRoomLayoutDefinition::MountKind kind,
                std::string semantic_id, std::int32_t order, bool visible) {
                const auto found =
                    std::ranges::find(document.spatial->layouts, id.text(),
                                      &core::editor::TypedEditorLayoutPreviewDocument::layout_id);
                if (found == document.spatial->layouts.end())
                    return false;
                auto layout = standalone_layout_definition(
                    *found, static_layout_default_style(m_dependencies.assets));
                layout.instance_id = std::move(instance);
                layout.mount_kind = kind;
                layout.standalone_fragment_host = false;
                layout.visible = visible;
                layout.order = order;
                using Kind = core::editor::TypedFocusedRoomLayoutDefinition::MountKind;
                if (kind == Kind::RoomOverlay)
                    layout.overlay_id = std::move(semantic_id);
                else
                    layout.placement_id = std::move(semantic_id);
                mounted_layouts.push_back(std::move(layout));
                return true;
            };
        using Kind = core::editor::TypedFocusedRoomLayoutDefinition::MountKind;
        for (const auto& overlay : state.room_resolution->presentation.overlays) {
            const auto authored_overlay = std::ranges::find(definition->overlays, overlay.overlay,
                                                            &core::compiled::RoomOverlay::id);
            const auto order =
                authored_overlay == definition->overlays.end() ? 0 : authored_overlay->order;
            if (!append_layout(overlay.layout, "overlay-" + overlay.overlay.text(),
                               Kind::RoomOverlay, overlay.overlay.text(), order, overlay.visible))
                return Result::failure(
                    {error("editor_preview.layout_missing",
                           "Resolved Room overlay is outside the Layout catalog.")});
        }
        for (const auto& placement : state.room_resolution->view.placements)
            if (placement.layout &&
                !append_layout(*placement.layout, "placement-" + placement.placement.text(),
                               Kind::RoomPlacement, placement.placement.text(),
                               placement.layout_order.value_or(0), true))
                return Result::failure(
                    {error("editor_preview.layout_missing",
                           "Resolved Room placement is outside the Layout catalog.")});
        if (!m_dependencies.scripts.static_initialization_failure().empty())
            return Result::failure(
                {error("editor_preview.static_room_initialization",
                       std::string(m_dependencies.scripts.static_initialization_failure()))});
        auto environment = m_dependencies.scripts.create_environment(data_asset_bindings(request));
        if (!environment)
            return Result::failure(script_error(environment.error()));
        state.script_environment = environment.value();
        state.static_room_gateway = &executor.gateway();
        state.query_provider =
            std::shared_ptr<runtime::RuntimeQueryProvider>(execution, &executor.gateway());
        state.cursor_commands =
            std::shared_ptr<runtime::RuntimeCursorCommandProvider>(execution, &executor.gateway());
        return prepared;
    }
    auto state_holder = std::make_unique<FocusedState>();
    auto& state = *state_holder;
    state.owner = {.kind = FocusedContentKind::Stage,
                   .project_instance_id = request.project_instance_id,
                   .record_id = request.record_id,
                   .revision = request.revision,
                   .apply_sequence = request.apply_sequence,
                   .room_adapter = true};
    state.cursors = document.cursors;
    state.environment = document.environment;
    state.materials = document.shader_materials;
    state.world = document.world;
    state.query_state = document.query_state;
    state.composition = document.composition;
    state.composition_execution_prepared = false;
    state.world_revision = request.apply_sequence;
    const auto generation = runtime::CapabilityGeneration::from_number(request.apply_sequence);
    if (!generation)
        return Result::failure({error("editor_preview.focused_generation_invalid",
                                      "Focused preview apply sequence must be nonzero")});
    auto environment = m_dependencies.scripts.create_environment(data_asset_bindings(request));
    if (!environment)
        return Result::failure(script_error(environment.error()));
    state.script_environment = *environment.value_if();
    state.query_provider = std::make_shared<FocusedRoomQueryProvider>(
        document.lua_admission, document.query_state, *generation);
    state.cursor_commands = std::make_shared<FocusedCursorCommandProvider>(
        state.query_provider, m_dependencies.set_cursor, m_dependencies.set_cursor_image,
        m_dependencies.clear_cursor);
    for (const auto& resource : request.resources) {
        if (resource.source_kind != "authoring-asset" || resource.kind != "image" ||
            !resource.asset_id)
            continue;
        const auto asset_id = core::AssetId::create(*resource.asset_id);
        if (!asset_id)
            continue;
        state.world_catalog.images.push_back(
            {.asset_id = *asset_id.value_if(),
             .logical_path = resource.logical_path,
             .sampler = resource.sampling == "nearest" ? MaterialTextureSampler::ClampNearest
                                                       : MaterialTextureSampler::ClampLinear});
    }
    for (const auto& animation : document.world.animations) {
        core::compiled::AnimationResource resource{
            decoded_id<core::AnimationId>(animation.id),
            animation.canvas,
            decoded_id<core::AnimationMotionId>(animation.default_motion_id),
            {}};
        for (const auto& motion : animation.motions) {
            core::compiled::SpriteAnimationMotion compiled_motion{
                decoded_id<core::AnimationMotionId>(motion.id), {}, motion.markers};
            for (const auto& frame : motion.frames)
                compiled_motion.frames.push_back(
                    {decoded_id<core::AssetId>(frame.asset_id), frame.duration_ms});
            resource.motions.push_back(std::move(compiled_motion));
        }
        auto appended = append_focused_animation(state.world_catalog, std::move(resource), request);
        if (!appended) {
            release_state(state);
            return Result::failure(std::move(appended).error());
        }
    }
    for (const auto& layout : document.layouts)
        state.layout_instance_ids.push_back(layout.instance_id);
    auto resolution =
        resolve_focused_room(document, m_dependencies.scripts, state.script_environment,
                             *state.query_provider, *generation);
    if (!resolution) {
        release_state(state);
        return Result::failure(std::move(resolution).error());
    }
    state.room_resolution = std::move(resolution.value_if()->first);
    mounted_layouts = std::move(resolution.value_if()->second);
    auto visuals = focused_visual_catalog(document, request.resources);
    if (!visuals) {
        release_state(state);
        return Result::failure(std::move(visuals).error());
    }
    auto snapshot =
        core::RoomLoweringDraftBuilder::prepare(*state.room_resolution, visuals.value());
    if (!snapshot) {
        release_state(state);
        return Result::failure(std::move(snapshot).error());
    }
    snapshot.value_if()->publication.revision =
        core::PresentationSnapshotRevision::from_number(request.apply_sequence);
    snapshot.value_if()->camera =
        core::PresentationCamera{{.size = document.world.presentation_space.size,
                                  .bounds = document.world.presentation_space.bounds,
                                  .edge_policy = document.world.presentation_space.edge_policy,
                                  .default_view = document.world.presentation_space.view,
                                  .views = {}},
                                 document.world.presentation_space.view};

    if (snapshot.value_if()->background)
        snapshot.value_if()->background->material_texture_overrides = focused_material_textures(
            document.world.background.material_textures, request.resources);
    for (auto& prop : snapshot.value_if()->props) {
        const auto* key = std::get_if<core::RoomPropPresentationKey>(&prop.key);
        if (key == nullptr)
            continue;
        const auto source = std::ranges::find_if(document.world.props, [&](const auto& candidate) {
            return candidate.prop_id == key->prop.text();
        });
        if (source != document.world.props.end())
            prop.material_texture_overrides =
                focused_material_textures(source->material_textures, request.resources);
    }
    for (auto& interactable : snapshot.value_if()->interactables) {
        const auto source =
            std::ranges::find_if(document.world.interactables, [&](const auto& candidate) {
                return candidate.interactable_id == interactable.interactable.text();
            });
        if (source != document.world.interactables.end())
            interactable.material_texture_overrides =
                focused_material_textures(source->material_textures, request.resources);
    }
    std::map<core::PresentationEnvironmentInstanceId, core::RoomEnvironmentId>
        authoring_environments;
    for (auto& environment : snapshot.value_if()->environments) {
        const auto source =
            std::ranges::find_if(document.world.environments, [&](const auto& candidate) {
                return environment.instance.text() ==
                       "room-" + std::to_string(document.room_id.size()) + "-" + document.room_id +
                           "-" + candidate.environment_id;
            });
        if (source != document.world.environments.end()) {
            authoring_environments.emplace(
                environment.instance, decoded_id<core::RoomEnvironmentId>(source->environment_id));
            environment.material_texture_overrides =
                focused_material_textures(source->material_textures, request.resources);
        }
    }

    const auto focused_property_value =
        [&](std::string_view owner_kind, std::string_view owner_id,
            const core::PropertyId& property) -> const core::editor::TypedFocusedScalar* {
        const auto found =
            std::ranges::find_if(document.query_state.properties, [&](const auto& item) {
                return !item.missing && item.identity.owner_kind == owner_kind &&
                       item.identity.owner_id == owner_id &&
                       item.identity.property_id == property.text();
            });
        return found == document.query_state.properties.end() ? nullptr : &found->value;
    };
    const auto append_authored_parameter = [&](const core::compiled::
                                                   MaterialApplicationParameterOverride& parameter,
                                               const core::PresentationOwner& owner,
                                               const core::MaterialOccurrence& occurrence,
                                               const core::MaterialId& material,
                                               std::string_view property_owner_kind,
                                               std::string_view property_owner_id) {
        core::PresentationMaterialParameter projected{owner,
                                                      occurrence,
                                                      material,
                                                      parameter.name,
                                                      std::nullopt,
                                                      std::nullopt,
                                                      core::MaterialClockPolicy::Gameplay};
        bool resolved = true;
        std::visit(
            [&](const auto& source) {
                using Source = std::decay_t<decltype(source)>;
                if constexpr (std::is_same_v<Source,
                                             core::compiled::MaterialApplicationLiteralSource>) {
                    projected.value = source.value;
                } else if constexpr (std::is_same_v<
                                         Source,
                                         core::compiled::MaterialApplicationStandardFacetSource>) {
                    if (parameter.type != core::compiled::MaterialParameterType::Float) {
                        resolved = false;
                        return;
                    }
                    switch (source.facet) {
                    case core::compiled::MaterialApplicationStandardFacet::OccurrenceTime:
                        projected.standard_facet = core::MaterialStandardFacet::OccurrenceTime;
                        break;
                    case core::compiled::MaterialApplicationStandardFacet::PaintWidth:
                        projected.standard_facet = core::MaterialStandardFacet::PaintWidth;
                        break;
                    case core::compiled::MaterialApplicationStandardFacet::PaintHeight:
                        projected.standard_facet = core::MaterialStandardFacet::PaintHeight;
                        break;
                    case core::compiled::MaterialApplicationStandardFacet::ViewportWidth:
                        projected.standard_facet = core::MaterialStandardFacet::ViewportWidth;
                        break;
                    case core::compiled::MaterialApplicationStandardFacet::ViewportHeight:
                        projected.standard_facet = core::MaterialStandardFacet::ViewportHeight;
                        break;
                    case core::compiled::MaterialApplicationStandardFacet::CameraZoom:
                        projected.standard_facet = core::MaterialStandardFacet::CameraZoom;
                        break;
                    }
                } else {
                    const auto* value = focused_property_value(property_owner_kind,
                                                               property_owner_id, source.property);
                    if (value == nullptr) {
                        resolved = false;
                        return;
                    }
                    if (parameter.type == core::compiled::MaterialParameterType::Float) {
                        if (const auto* number = std::get_if<double>(value))
                            projected.value = core::compiled::MaterialParameterValue{*number};
                        else if (const auto* integer = std::get_if<std::int64_t>(value))
                            projected.value = core::compiled::MaterialParameterValue{
                                static_cast<double>(*integer)};
                        else
                            resolved = false;
                    } else if (parameter.type == core::compiled::MaterialParameterType::Int) {
                        if (const auto* integer = std::get_if<std::int64_t>(value))
                            projected.value = core::compiled::MaterialParameterValue{*integer};
                        else
                            resolved = false;
                    } else if (parameter.type == core::compiled::MaterialParameterType::Bool) {
                        if (const auto* flag = std::get_if<bool>(value))
                            projected.value = core::compiled::MaterialParameterValue{*flag};
                        else
                            resolved = false;
                    } else {
                        resolved = false;
                    }
                }
            },
            parameter.source);
        if (resolved && (projected.value || projected.standard_facet))
            snapshot.value_if()->publication.material_parameters.push_back(std::move(projected));
    };

    if (const auto& background = snapshot.value_if()->background;
        background && background->material && background->material_owner) {
        for (const auto& parameter : background->material_parameters)
            append_authored_parameter(parameter, *background->material_owner,
                                      core::MaterialOccurrence{core::stage_background_material()},
                                      *background->material, "room", document.room_id);
    }
    for (const auto& actor : snapshot.value_if()->actors) {
        if (!actor.material_owner)
            continue;
        for (const auto& layer : actor.layers) {
            if (!layer.material)
                continue;
            for (const auto& parameter : layer.material_parameters)
                append_authored_parameter(
                    parameter, *actor.material_owner,
                    core::MaterialOccurrence{core::stage_actor_material(actor.key, layer.id)},
                    *layer.material, "character", actor.character.text());
        }
    }
    for (const auto& interactable : snapshot.value_if()->interactables) {
        if (!interactable.material || !interactable.material_owner)
            continue;
        const auto source =
            std::ranges::find_if(document.world.interactables, [&](const auto& candidate) {
                return candidate.interactable_id == interactable.interactable.text();
            });
        if (source == document.world.interactables.end())
            continue;
        for (const auto& parameter : source->material_parameters)
            append_authored_parameter(
                parameter, *interactable.material_owner,
                core::MaterialOccurrence{core::stage_interactable_material(interactable)},
                *interactable.material, "interactable", interactable.interactable.text());
    }
    for (const auto& prop : snapshot.value_if()->props) {
        if (!prop.material)
            continue;
        const auto* key = std::get_if<core::RoomPropPresentationKey>(&prop.key);
        if (key == nullptr)
            continue;
        for (const auto& parameter : prop.material_parameters)
            append_authored_parameter(parameter, prop.owner,
                                      core::MaterialOccurrence{core::stage_prop_material(prop.key)},
                                      *prop.material, "room", key->room.text());
    }
    for (const auto& environment : snapshot.value_if()->environments) {
        for (const auto& parameter : environment.material_parameters)
            append_authored_parameter(
                parameter, environment.owner,
                core::MaterialOccurrence{core::stage_environment_material(environment.instance)},
                environment.material, "room", document.room_id);
    }
    // Adapt the bounded preview document to the same Room lowering as runtime publication.
    const auto bounds = [](const auto& rect) {
        return core::compiled::NormalizedRect{rect.x, rect.y, rect.width, rect.height};
    };
    std::vector<core::compiled::RoomAnchor> anchors;
    for (const auto& anchor : document.world.anchors)
        anchors.push_back({decoded_id<core::RoomAnchorId>(anchor.id), bounds(anchor.bounds)});
    std::vector<core::compiled::RoomPlacement> placements;
    for (const auto& placement : document.world.placements)
        placements.push_back(
            {decoded_id<core::RoomPlacementId>(placement.id),
             bounds(placement.bounds),
             {.label = std::nullopt,
              .layout = placement.layout_id
                            ? std::optional{decoded_id<core::LayoutId>(*placement.layout_id)}
                            : std::nullopt,
              .layout_order = placement.layout_order}});
    std::vector<core::compiled::RoomOverlay> overlays;
    for (const auto& overlay : document.world.overlays)
        overlays.push_back({decoded_id<core::RoomOverlayId>(overlay.overlay_id),
                            decoded_id<core::LayoutId>(overlay.layout_id),
                            {},
                            overlay.visible,
                            overlay.order});
    std::map<core::InteractableInstanceId, core::compiled::InteractablePresentation> interactables;
    for (const auto& entry : document.world.interactables) {
        auto& presentation =
            interactables[decoded_id<core::InteractableInstanceId>(entry.interactable_id)];
        presentation.material_parameters = entry.material_parameters;
    }
    std::vector<core::compiled::RoomHotspot> hotspots;
    std::set<std::pair<std::string, std::string>> seen;
    for (const auto& hotspot : document.world.hotspots) {
        auto id = decoded_id<core::HotspotId>(hotspot.hotspot_id);
        if (hotspot.owner_kind == "room") {
            if (hotspot.bounds)
                hotspots.push_back({id,
                                    hotspot.label,
                                    {},
                                    hotspot.input_order,
                                    core::compiled::NoHotspotHighlight{},
                                    {bounds(*hotspot.bounds)},
                                    core::compiled::NoHotspotTarget{},
                                    std::nullopt});
            continue;
        }
        if (!seen.emplace(hotspot.owner_id, hotspot.hotspot_id).second)
            continue;
        auto& presentation =
            interactables[decoded_id<core::InteractableInstanceId>(hotspot.owner_id)];
        core::compiled::InteractableHotspotBehavior behavior{id,
                                                             hotspot.label,
                                                             {},
                                                             hotspot.input_order,
                                                             core::compiled::NoHotspotHighlight{},
                                                             core::compiled::NoHotspotTarget{},
                                                             std::nullopt};
        if (hotspot.input_region)
            presentation.input_regions.push_back(*hotspot.input_region);
    }
    const core::compiled::WorldPresentationSpace space{
        document.world.presentation_space.size,
        document.world.presentation_space.bounds,
        document.world.presentation_space.edge_policy,
        document.world.presentation_space.view,
        {}};
    const core::RoomStageGeometry geometry{&space,   anchors,  placements,
                                           hotspots, overlays, std::move(authoring_environments)};
    const auto& reference_size = document.environment.reference_resolution;
    const core::RoomStageCatalog catalog{
        {static_cast<float>(reference_size.width), static_cast<float>(reference_size.height)},
        [&](const core::compiled::Visual& visual) -> std::optional<Size> {
            if (const auto* still = std::get_if<core::compiled::ImageVisual>(&visual)) {
                for (const auto& resource : request.resources)
                    if (resource.asset_id && *resource.asset_id == still->image.text() &&
                        resource.width && resource.height)
                        return Size{static_cast<float>(*resource.width),
                                    static_cast<float>(*resource.height)};
            } else if (const auto* selected =
                           std::get_if<core::compiled::AnimationVisual>(&visual)) {
                const auto& id = selected->animation;
                for (const auto& animation : document.world.animations)
                    if (animation.id == id.text())
                        return Size{static_cast<float>(animation.canvas.width),
                                    static_cast<float>(animation.canvas.height)};
            }
            return std::nullopt;
        },
        [&](std::string_view path) -> std::optional<core::AssetId> {
            for (const auto& resource : request.resources)
                if (resource.logical_path == path && resource.asset_id)
                    return decoded_id<core::AssetId>(*resource.asset_id);
            return std::nullopt;
        },
        [&](const core::InteractableInstanceId& id)
            -> const core::compiled::InteractablePresentation* {
            auto found = interactables.find(id);
            return found == interactables.end() ? nullptr : &found->second;
        }};
    const auto& previous = m_committed.occurrences;
    std::vector<core::StageCastVisual> stage_cast;
    for (auto& actor : snapshot.value_if()->actors) {
        const auto* key = std::get_if<core::RoomCastActorKey>(&actor.key);
        if (!key)
            continue;
        const auto source = std::ranges::find_if(document.world.cast, [&](const auto& value) {
            return value.entry_id == key->entry.text();
        });
        if (source == document.world.cast.end())
            continue;
        core::StageNodePath path;
        for (const auto& id : source->stage_node_path)
            path.push_back(decoded_id<core::StageNodeId>(id));
        auto visual = actor;
        visual.room_placement.reset();
        visual.room_bounds.reset();
        stage_cast.push_back({decoded_id<core::StageMountSlotId>(source->stage_slot_id),
                              std::move(path), std::move(visual)});
    }
    const core::RoomStageSource room{
        core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
        decoded_id<core::RoomId>(document.room_id),
        nullptr,
        *snapshot.value_if(),
        state.room_resolution->presentation.overlays,
        {},
        true,
        nullptr,
        &geometry,
        std::nullopt,
        state.room_resolution->presentation.stage_drafts,
        nullptr,
        {},
        {},
        {},
        {},
        stage_cast};
    if (!document.spatial) {
        release_state(state);
        return Result::failure(
            {error("editor_preview.invalid_room_stack", "Room requires an explicit Stage stack.")});
    }
    auto stages = core::RoomStageProjection::prepare(previous, catalog, {room},
                                                     *document.spatial->definitions);
    if (!stages) {
        release_state(state);
        return Result::failure(std::move(stages).error());
    }
    auto spatial =
        prepare_stage_state(request, *document.spatial, mounted_layouts,
                            decoded_id<core::RoomId>(document.room_id), std::move(stages).value());
    if (!spatial) {
        release_state(state);
        return Result::failure(std::move(spatial).error());
    }
    state.occurrences = std::move(spatial.value()->occurrences);
    state.world_catalog = std::move(spatial.value()->world_catalog);
    state.controllers = std::move(spatial.value()->controllers);
    state.controller_audio_paths = std::move(spatial.value()->controller_audio_paths);
    snapshot.value_if()->publication.stages =
        std::make_shared<const core::StageSnapshot>(state.occurrences.snapshot());
    state.snapshot = std::move(snapshot.value_if()->publication);
    state.static_gameplay_values.mode = "room";
    state.static_gameplay_values.room = state.room_resolution->view;
    state.static_gameplay_values.inventory = {};
    state.static_gameplay_values.text_log = {};
    return Result::success(std::move(state_holder));
}

core::Result<std::unique_ptr<FocusedPreviewPresenter::FocusedState>, core::Diagnostics>
FocusedPreviewPresenter::prepare_stage_state(
    const core::editor::FocusedEditorDocumentRequest& request,
    const core::editor::TypedEditorStagePreviewDocument& document,
    std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& mounted_layouts,
    std::optional<core::RoomId> room, std::optional<core::StageOccurrences> projected,
    bool defer_script_environment)
{
    using Result = core::Result<std::unique_ptr<FocusedState>, core::Diagnostics>;
    if (document.composition_context) {
        const auto& context = *document.composition_context;
        if (!request.composition_adapter || context.composition.text() != request.record_id)
            return Result::failure(
                {error("editor_preview.composition_owner",
                       "Composition preview owner does not match its context.")});
        // The synthetic Stage exists only in this candidate. The Composition
        // mount goes through the same native input binding/expansion as gameplay.
        auto definitions = std::make_shared<core::SpatialDefinitions>(*document.definitions);
        const auto stage_id = decoded_id<core::StageId>("preview-composition");
        core::StageNode camera{.id = decoded_id<core::StageNodeId>("preview-camera")};
        const auto reference = document.environment.project_display.reference_resolution;
        if (context.space == core::StageSpace::Canvas2D)
            camera.attachments.emplace_back(core::Camera{core::Canvas2D{
                {static_cast<float>(reference.width), static_cast<float>(reference.height)},
                1,
                1000}});
        else {
            camera.transform.position.z = 10;
            camera.attachments.emplace_back(core::Camera{core::Perspective3D{}});
        }
        core::StageNode instance{.id = decoded_id<core::StageNodeId>("preview-instance"),
                                 .composition = context.composition,
                                 .inputs = context.inputs};
        core::Stage stage{stage_id,
                          context.space,
                          {camera, instance},
                          {{{{}, {camera.id}}, core::ViewportOutput{}}}};
        stage.preview_host = true;
        auto validated = core::validate_stage_definition(*definitions, stage);
        if (!validated)
            return Result::failure(std::move(validated).error());
        auto [preview_stage, inserted] = definitions->stages.emplace(stage_id, std::move(stage));
        if (!inserted)
            return Result::failure(
                {error("editor_preview.composition_context",
                       "Composition preview cannot contain a conflicting transient Stage.")});
        if (context.space == core::StageSpace::World3D || request.static_only) {
            // Frame the effective, bound geometry, not the authored defaults.
            // This temporary expansion has no resource or presentation leases.
            core::StageOccurrences framing;
            auto mounted = framing.recompose(
                *definitions,
                {{{core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
                   decoded_id<core::StageMountSlotId>("preview-composition")},
                  stage_id}});
            if (!mounted)
                return Result::failure(std::move(mounted).error());
            const auto& snapshot = framing.snapshot();
            if (context.space == core::StageSpace::Canvas2D) {
                auto samples = stage_detail::sample_static_stage_motion(
                    snapshot, snapshot.stages.front(), document.sample_time_ms.value_or(0));
                if (!samples)
                    return Result::failure(std::move(samples).error());
                auto geometry =
                    core::evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs.front(),
                                                 {0, 0, static_cast<float>(reference.width),
                                                  static_cast<float>(reference.height)},
                                                 snapshot.desired, samples.value().eval);
                if (!geometry)
                    return Result::failure(std::move(geometry).error());
                if (!geometry.value().sprites.empty()) {
                    const float inf = std::numeric_limits<float>::infinity();
                    Vec2 minimum{inf, inf}, maximum{-inf, -inf};
                    const bool only_emitters =
                        std::ranges::all_of(geometry.value().sprites, [](const auto& sprite) {
                            return sprite.particles.has_value();
                        });
                    for (const auto& sprite : geometry.value().sprites)
                        for (const auto& point :
                             only_emitters
                                 ? emitter_framing_corners(snapshot.stages.front(),
                                                           geometry.value(), sprite, reference)
                                 : sprite.corners) {
                            if (!std::isfinite(point.x) || !std::isfinite(point.y))
                                return Result::failure(
                                    {error("editor_preview.composition_framing",
                                           "Composition bounds are not finite.")});
                            minimum = {std::min(minimum.x, point.x), std::min(minimum.y, point.y)};
                            maximum = {std::max(maximum.x, point.x), std::max(maximum.y, point.y)};
                        }
                    const float width = static_cast<float>(reference.width);
                    const float height = static_cast<float>(reference.height);
                    const float fit = 1.2f * std::max((maximum.x - minimum.x) / width,
                                                      (maximum.y - minimum.y) / height);
                    auto& framed = preview_stage->second.nodes.front();
                    auto& lens = std::get<core::Canvas2D>(
                        std::get<core::Camera>(framed.attachments.front()).projection);
                    lens.zoom = fit > 0 ? 1 / fit : 1;
                    framed.transform.position = {minimum.x + (maximum.x - minimum.x - width) / 2,
                                                 minimum.y + (maximum.y - minimum.y - height) / 2,
                                                 0};
                    if (!std::isfinite(lens.zoom) || lens.zoom <= 0 ||
                        !std::isfinite(framed.transform.position.x) ||
                        !std::isfinite(framed.transform.position.y))
                        return Result::failure(
                            {error("editor_preview.composition_framing",
                                   "Composition bounds exceed the preview camera range.")});
                }
            } else {
                auto geometry =
                    core::evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                                {0, 0, static_cast<float>(reference.width),
                                                 static_cast<float>(reference.height)},
                                                snapshot.desired);
                if (!geometry)
                    return Result::failure(std::move(geometry).error());
                if (!geometry.value().draws.empty()) {
                    const float inf = std::numeric_limits<float>::infinity();
                    Vec3 minimum{inf, inf, inf}, maximum{-inf, -inf, -inf};
                    for (const auto& draw : geometry.value().draws) {
                        core::InputBox bounds;
                        if (const auto* rect = std::get_if<Rect>(&draw.shape))
                            bounds = {{rect->x, rect->y, 0},
                                      {rect->x + rect->width, rect->y + rect->height, 0}};
                        else
                            bounds = std::get<core::InputBox>(draw.shape);
                        for (const float x : {bounds.minimum.x, bounds.maximum.x})
                            for (const float y : {bounds.minimum.y, bounds.maximum.y})
                                for (const float z : {bounds.minimum.z, bounds.maximum.z}) {
                                    const auto p = core::transform_point(draw.world, {x, y, z});
                                    minimum = {std::min(minimum.x, p.x), std::min(minimum.y, p.y),
                                               std::min(minimum.z, p.z)};
                                    maximum = {std::max(maximum.x, p.x), std::max(maximum.y, p.y),
                                               std::max(maximum.z, p.z)};
                                }
                    }
                    auto& framed = preview_stage->second.nodes.front();
                    auto& lens = std::get<core::Perspective3D>(
                        std::get<core::Camera>(framed.attachments.front()).projection);
                    const float aspect = static_cast<float>(reference.width) / reference.height;
                    const float half_x = (maximum.x - minimum.x) / 2;
                    const float half_y = (maximum.y - minimum.y) / 2;
                    const float tangent =
                        std::tan(lens.vertical_fov_degrees * std::numbers::pi_v<float> / 360);
                    // A particle pool has no extent, so keep the default camera distance.
                    const bool only_emitters =
                        std::ranges::all_of(geometry.value().draws, [](const auto& draw) {
                            return std::holds_alternative<core::WorldParticles>(draw.attachment);
                        });
                    const float distance =
                        std::max(only_emitters ? framed.transform.position.z : 1.0f,
                                 1.2f * std::max(half_y, half_x / aspect) / tangent);
                    framed.transform.position = {minimum.x + half_x, minimum.y + half_y,
                                                 maximum.z + distance};
                    lens.far_clip = std::max(lens.far_clip, maximum.z - minimum.z + distance + 1);
                    if (!std::isfinite(framed.transform.position.x) ||
                        !std::isfinite(framed.transform.position.y) ||
                        !std::isfinite(framed.transform.position.z) ||
                        !std::isfinite(lens.far_clip))
                        return Result::failure(
                            {error("editor_preview.composition_framing",
                                   "Composition bounds exceed the preview camera range.")});
                }
            }
        }
        auto wrapped = document;
        wrapped.definitions = std::move(definitions);
        wrapped.mounts = {{decoded_id<core::StageMountSlotId>(stage_id.text()), stage_id}};
        wrapped.composition_context.reset();
        if (wrapped.model_preview_fades && wrapped.model_preview_fades->target)
            wrapped.model_preview_fades->target->composition_instances.push_back({instance.id});
        return prepare_stage_state(request, wrapped, mounted_layouts, std::nullopt, std::nullopt,
                                   defer_script_environment);
    }
    auto state_holder = std::make_unique<FocusedState>();
    auto& state = *state_holder;
    state.resource_stage_generation = request.resource_stage_generation;
    state.owner = {.kind = FocusedContentKind::Stage,
                   .project_instance_id = request.project_instance_id,
                   .record_id = request.record_id,
                   .revision = request.revision,
                   .apply_sequence = request.apply_sequence,
                   .composition_adapter = request.composition_adapter};
    state.environment = core::editor::TypedFocusedRoomPreviewEnvironment{
        .profile_name = document.environment.profile_name,
        .native_resolution = document.environment.native_resolution,
        .reference_resolution = document.environment.project_display.reference_resolution,
        .world_raster_policy = document.environment.project_display.world_raster_policy ==
                                       core::compiled::WorldRasterPolicy::Native
                                   ? "native"
                                   : "capped",
        .bar_color = document.environment.project_display.bar_color,
        .accessibility = document.environment.accessibility};
    state.materials = document.shader_materials;
    state.sample_time_ms = state.authored_sample_time_ms = document.sample_time_ms;
    state.model_preview_fades = document.model_preview_fades;
    state.spring_bone_preview = document.spring_bone_preview;
    state.hotspot_focus = document.hotspot_focus;
    state.static_only = request.static_only;
    if (!request.static_only && document.controllers)
        state.controllers = document.controllers;
    if (state.controllers) {
        for (const auto& asset : state.controllers->catalog.assets) {
            if (asset.kind != core::compiled::AssetKind::Audio)
                continue;
            const auto resource = std::ranges::find_if(request.resources, [&](const auto& entry) {
                return entry.source_kind == "authoring-asset" && entry.kind == "audio" &&
                       entry.asset_id == asset.id.text() &&
                       entry.logical_path == "project:/" + asset.path;
            });
            if (resource == request.resources.end())
                return Result::failure({error(
                    "editor_preview.controller_audio_unadmitted",
                    "Controller Audio Asset is outside the focused manifest: " + asset.id.text())});
            state.controller_audio_paths.emplace(asset.id, resource->logical_path);
        }
    }
    state.world_catalog.text_style_playback = document.text_style_playback;
    if (document.localization)
        state.world_catalog.localization =
            std::make_shared<const core::compiled::Localization>(*document.localization);
    if (!request.static_only && document.localization) {
        auto fonts = prepare_focused_text_fonts(request, document);
        if (!fonts)
            return Result::failure(std::move(fonts).error());
        state.world_catalog.text_fonts = std::move(fonts).value();
    }
    state.world_catalog.text_materials =
        std::make_shared<const ShaderMaterialProject>(document.shader_materials);
    std::set<core::AssetId> images;
    std::set<core::AssetId> alpha_images;
    std::set<core::AssetId> region_mask_images;
    std::set<core::AssetId> nearest_images;
    std::set<std::string> paths;
    for (const auto& resource : request.resources) {
        paths.insert(resource.logical_path);
        if (resource.source_kind != "authoring-asset" || resource.kind != "image" ||
            !resource.asset_id)
            continue;
        auto id = core::AssetId::create(*resource.asset_id);
        if (!id)
            return Result::failure(
                {error("editor_preview.invalid_asset_id", "Invalid Stage manifest Asset ID.")});
        images.insert(id.value());
        if (resource.retain_alpha_coverage)
            alpha_images.insert(id.value());
        if (resource.retain_region_mask_coverage)
            region_mask_images.insert(id.value());
        if (resource.sampling == "nearest")
            nearest_images.insert(id.value());
        state.world_catalog.images.push_back({id.value(), resource.logical_path,
                                              resource.sampling == "nearest"
                                                  ? MaterialTextureSampler::ClampNearest
                                                  : MaterialTextureSampler::ClampLinear});
    }
    core::Diagnostics diagnostics;
    const auto require_image = [&](const core::AssetId& asset, bool alpha = false) {
        if (!(alpha ? alpha_images : images).contains(asset))
            diagnostics.push_back(
                error("editor_preview.manifest_asset_missing",
                      "Stage image or alpha coverage is outside the manifest: " + asset.text()));
    };
    const auto require_material =
        [&](const std::optional<core::compiled::MaterialApplication>& application) {
            if (!application)
                return;
            const auto parsed = parse_material_id(application->material.text());
            if (!parsed.ok() || !find_material(document.shader_materials, *parsed.id))
                diagnostics.push_back(error("editor_preview.material_missing",
                                            "Stage Material is outside the candidate catalog: " +
                                                application->material.text()));
            for (const auto& texture : application->textures)
                require_image(texture.source);
        };
    for (const auto& material : document.shader_materials.materials) {
        if (!find_shader(document.shader_materials, material.shader))
            diagnostics.push_back(error("editor_preview.material_shader_missing",
                                        "Stage Material references a missing Shader."));
        for (const auto& texture : material.textures)
            if (!texture.source.empty() && !paths.contains(texture.source))
                diagnostics.push_back(
                    error("editor_preview.manifest_path_missing",
                          "Stage Material texture is outside the manifest: " + texture.source));
    }
    auto prepared_videos =
        append_focused_prepared_videos(state.world_catalog, document.prepared_videos, request);
    if (!prepared_videos)
        return Result::failure(std::move(prepared_videos).error());
    for (const auto& animation : document.animations) {
        for (const auto& motion : animation.motions)
            for (const auto& frame : motion.frames) {
                const auto prepared =
                    std::ranges::find_if(request.resources, [&](const auto& resource) {
                        return resource.source_kind == "prepared-media" &&
                               resource.asset_id == frame.image.text();
                    });
                if (prepared == request.resources.end())
                    require_image(frame.image);
            }
        auto appended = append_focused_animation(state.world_catalog, animation, request);
        if (!appended)
            return Result::failure(std::move(appended).error());
    }
    const auto require_visual = [&](const std::optional<core::compiled::Visual>& visual,
                                    bool alpha) {
        if (!visual)
            return;
        if (const auto* image = std::get_if<core::compiled::ImageVisual>(&*visual))
            require_image(image->image, alpha);
        else if (const auto* selected = std::get_if<core::compiled::AnimationVisual>(&*visual)) {
            const auto& animation = *selected;
            const auto found = std::ranges::find(document.animations, animation.animation,
                                                 &core::compiled::AnimationResource::id);
            if (found == document.animations.end()) {
                diagnostics.push_back(error("editor_preview.animation_missing",
                                            "Stage Animation motion is outside the catalog."));
                return;
            }
            const auto motion =
                std::ranges::find(found->motions, animation.motion.value_or(found->default_motion),
                                  &core::compiled::SpriteAnimationMotion::id);
            if (motion == found->motions.end()) {
                diagnostics.push_back(error("editor_preview.animation_missing",
                                            "Stage Animation motion is outside the catalog."));
                return;
            }
            if (alpha)
                for (const auto& frame : motion->frames)
                    if (images.contains(frame.image))
                        require_image(frame.image, true);
        }
    };
    const core::PresentationOwner mount_owner =
        document.inline_stage_room
            ? core::PresentationOwner{core::CurrentRoomPresentationOwner{
                  core::RoomVisitInstanceId::from_number(1), *document.inline_stage_room}}
        : room ? core::PresentationOwner{core::RoomPresentationOwner{*room}}
               : core::PresentationOwner{
                     core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)}};
    std::vector<core::StageMount> mounts;
    std::map<core::StageMountKey, core::Stage> context_stages;
    for (const auto& mount : document.mounts) {
        core::StageMount entry{{mount_owner, mount.slot}, mount.stage};
        if (mount.context_slot) {
            entry.declared = core::StageMountKey{mount_owner, *mount.context_slot};
            // Siblings supply surfaces; their own viewports would cover the focused Stage.
            const auto definition = document.definitions->stages.find(mount.stage);
            if (!mounts.empty() && definition != document.definitions->stages.end()) {
                auto stage = definition->second;
                for (auto& output : stage.outputs)
                    if (auto* viewport = std::get_if<core::ViewportOutput>(&output.target))
                        viewport->visible = viewport->admits_input = false;
                context_stages.emplace(entry.key, std::move(stage));
            }
        }
        mounts.push_back(std::move(entry));
    }
    if (projected)
        state.occurrences = std::move(*projected);
    else {
        auto occurrences =
            m_committed.occurrences.prepare(*document.definitions, mounts, context_stages);
        if (!occurrences)
            return Result::failure(std::move(occurrences).error());
        state.occurrences = std::move(occurrences).value();
    }
    for (const auto& output : state.occurrences.snapshot().outputs)
        for (const auto& pass : output.postprocess)
            require_material(pass);
    for (const auto& stage : state.occurrences.snapshot().stages) {
        for (const auto& node : stage.nodes) {
            require_material(node.flatten_material);
            const bool visual_alpha =
                std::ranges::any_of(node.attachments, [](const auto& attachment) {
                    const auto* region = std::get_if<core::InputRegion>(&attachment);
                    return region && region->sample_visual_alpha;
                });
            for (const auto& attachment : node.attachments) {
                if (const auto* visual = std::get_if<core::Visual>(&attachment)) {
                    require_visual(visual->source, visual_alpha);
                    require_material(visual->material);
                } else if (const auto* compositing = std::get_if<core::Compositing>(&attachment)) {
                    if (compositing->mask && compositing->mask->image())
                        require_image(*compositing->mask->image(), false);
                } else if (const auto* deformation = std::get_if<core::Deformation>(&attachment)) {
                    if (deformation->influence)
                        require_image(deformation->influence->image, false);
                } else if (const auto* mesh = std::get_if<core::Mesh>(&attachment)) {
                    if (mesh->texture)
                        require_image(*mesh->texture, visual_alpha);
                    require_material(mesh->material);
                } else if (const auto* model = std::get_if<core::Model>(&attachment)) {
                    for (const auto& [slot, override] : model->material_overrides) {
                        if (!override.application)
                            continue;
                        require_material(override.application);
                        const auto* material =
                            find_material(document.shader_materials,
                                          MaterialId(override.application->material.text()));
                        const auto* shader =
                            material ? find_shader(document.shader_materials, material->shader)
                                     : nullptr;
                        if (!shader)
                            continue;
                        for (const auto& [key, image] : model->textures) {
                            if (key.material != slot)
                                continue;
                            const auto name =
                                "s_" + std::string(core::model_texture_channel_name(key.channel));
                            if (std::ranges::none_of(shader->samplers, [&](const auto& sampler) {
                                    return sampler.name == name;
                                }))
                                diagnostics.push_back(error("model.texture_channel_invalid",
                                                            "Model texture override targets an "
                                                            "undeclared shader sampler: " +
                                                                name));
                        }
                    }
                } else if (const auto* region = std::get_if<core::InputRegion>(&attachment)) {
                    if (const auto* highlight =
                            std::get_if<core::compiled::MaterialHotspotHighlight>(
                                &region->highlight)) {
                        const auto* material = find_material(
                            document.shader_materials, MaterialId(highlight->material.text()));
                        if (!material || material->role != ShaderRole::HotspotOverlay)
                            diagnostics.push_back(
                                error("editor_preview.material_missing",
                                      "Input Region requires a HotspotOverlay Material"));
                        for (const auto& texture : highlight->material_textures)
                            require_image(texture.source);
                    }
                    if (region->alpha_mask) {
                        if (region->mask_mode == core::InputMaskMode::Indexed &&
                            !nearest_images.contains(*region->alpha_mask))
                            diagnostics.push_back(
                                error("spatial.indexed_mask_requires_nearest",
                                      "Indexed Input Region mask requires Nearest sampling."));
                        if (!region->uses_explicit_mask_coverage())
                            require_image(*region->alpha_mask, true);
                        else if (!region_mask_images.contains(*region->alpha_mask))
                            diagnostics.push_back(error(
                                "editor_preview.manifest_asset_missing",
                                "Explicit Input Region mask coverage is outside the manifest: " +
                                    region->alpha_mask->text()));
                    }
                } else if (const auto* drop = std::get_if<core::DropSurface>(&attachment)) {
                    const auto require_mask = [&](const core::AssetId& id) {
                        if (!region_mask_images.contains(id))
                            diagnostics.push_back(
                                error("editor_preview.manifest_asset_missing",
                                      "Drop Surface mask coverage is outside the manifest: " +
                                          id.text()));
                    };
                    if (const auto* canvas = std::get_if<core::CanvasDropRegion>(&drop->geometry)) {
                        if (canvas->region.mask)
                            require_mask(*canvas->region.mask);
                        if (canvas->depth)
                            require_mask(canvas->depth->image);
                    } else if (const auto* plane =
                                   std::get_if<core::WorldDropPlane>(&drop->geometry);
                               plane && plane->region.mask)
                        require_mask(*plane->region.mask);
                } else if (const auto* emitter = std::get_if<core::ParticleEmitter>(&attachment)) {
                    require_material(emitter->process_material);
                    require_material(emitter->draw_material);
                } else if (const auto* panel = std::get_if<core::LayoutSurface>(&attachment)) {
                    require_material(panel->material);
                    const auto layout = std::ranges::find(
                        document.layouts, panel->layout.text(),
                        &core::editor::TypedEditorLayoutPreviewDocument::layout_id);
                    if (layout == document.layouts.end()) {
                        diagnostics.push_back(
                            error("editor_preview.layout_missing",
                                  "Stage LayoutSurface has no candidate Layout."));
                        continue;
                    }
                    for (const auto* source : {&layout->rml, &layout->rcss, &layout->lua})
                        if (source->kind == core::editor::TypedEditorLayoutSourceComponent::Kind::
                                                LogicalAsset &&
                            !paths.contains(source->value))
                            diagnostics.push_back(
                                error("editor_preview.manifest_path_missing",
                                      "Stage Layout source is outside the manifest."));
                    auto prefix = m_dependencies.standalone_layout_style_prefix(
                        layout->layout_kind == core::editor::EditorPreviewLayoutKind::Fragment);
                    if (request.static_only)
                        prefix =
                            static_layout_default_style(m_dependencies.assets, std::move(prefix));
                    auto definition = standalone_layout_definition(*layout, std::move(prefix));
                    definition.instance_id = "surface-" + std::to_string(node.occurrence.number());
                    definition.surface_node = node.occurrence;
                    definition.surface_size = {panel->width, panel->height};
                    mounted_layouts.push_back(std::move(definition));
                }
            }
        }
    }
    if (!diagnostics.empty())
        return Result::failure(std::move(diagnostics));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(request.apply_sequence);
    snapshot.stages = std::make_shared<const core::StageSnapshot>(state.occurrences.snapshot());
    state.snapshot = std::move(snapshot);
    // The Room candidate owns the single Lua environment and query provider.
    if (room || defer_script_environment)
        return Result::success(std::move(state_holder));
    const auto generation = runtime::CapabilityGeneration::from_number(request.apply_sequence);
    if (!generation)
        return Result::failure(
            {error("editor_preview.focused_generation_invalid", "Invalid Stage generation.")});
    auto environment = m_dependencies.scripts.create_environment(data_asset_bindings(request));
    if (!environment)
        return Result::failure(script_error(environment.error()));
    state.script_environment = environment.value();
    state.query_provider = std::make_shared<FocusedRoomQueryProvider>(
        core::editor::TypedFocusedRoomLuaAdmission{}, core::editor::TypedFocusedRoomQueryState{},
        *generation);
    state.cursor_commands = std::make_shared<FocusedCursorCommandProvider>(
        state.query_provider, m_dependencies.set_cursor, m_dependencies.set_cursor_image,
        m_dependencies.clear_cursor);
    return Result::success(std::move(state_holder));
}

bool FocusedPreviewPresenter::apply_transform_delta(
    const core::editor::StageTransformDeltaRequest& request)
{
    const auto& delta = request.delta;
    auto& owner = m_committed.owner;
    if (m_committed.static_only || m_committed.character_audition ||
        m_committed.model_preview_fades || m_candidate || m_non_room_candidate ||
        owner.kind != FocusedContentKind::Stage || owner.room_adapter ||
        owner.composition_adapter || owner.project_instance_id != delta.project_instance_id ||
        owner.record_id != delta.record_id || owner.revision != delta.base_revision ||
        delta.next_revision.empty() || delta.next_revision == delta.base_revision ||
        request.apply_sequence <= m_latest_apply_sequence ||
        request.resource_stage_generation != m_resource_generation ||
        request.resource_stage_generation != m_committed.resource_stage_generation ||
        !m_committed.snapshot)
        return false;
    const auto& stages = m_committed.occurrences.snapshot().stages;
    const auto stage = std::ranges::find_if(
        stages, [&](const auto& mounted) { return mounted.stage.text() == delta.record_id; });
    if (stage == stages.end())
        return false;
    auto candidate =
        m_committed.occurrences.prepare_direct_transforms(stage->stage, delta.transforms);
    if (!candidate)
        return false;
    auto snapshot = std::make_shared<const core::StageSnapshot>(candidate.value().snapshot());
    // Keep controller-spawned children in the rendered frame only.
    auto rendered = m_controller_host ? m_controller_host->compose_transients(snapshot) : snapshot;
#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (m_committed.has_transient_patch) {
        const auto* frame = m_dependencies.stage.frame();
        if (!frame)
            return false;
        auto publication = *m_committed.snapshot;
        publication.revision =
            core::PresentationSnapshotRevision::from_number(request.apply_sequence);
        publication.stages = rendered;
        if (!m_dependencies.stage.reconcile_focused_in_place(publication, frame->viewport,
                                                             m_dependencies.admit_live_stage))
            return false;
        m_committed.snapshot->revision = publication.revision;
        m_committed.has_transient_patch = false;
        m_committed.transient_snapshot.reset();
    } else
#endif
        if (!m_dependencies.stage.apply_focused_transform_snapshot(std::move(rendered)))
        return false;
    m_committed.occurrences = std::move(candidate).value();
    m_committed.snapshot->stages = std::move(snapshot);
    owner.revision = delta.next_revision;
    // The Lua environment and its capability generation were not replaced.
    // Direct transform deltas preserve every occurrence and audio lease, so
    // an active Stage audio audition continues with the updated poses.
    m_latest_apply_sequence = request.apply_sequence;
    m_committed.sample_generation = request.apply_sequence;
    m_committed.sample_request_seq = 0;
    m_committed.controller_request_seq = 0;
#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
    m_committed.transient_request_seq = 0;
    if (!m_committed.committed_stage_data_json.empty())
        m_committed.committed_stage_data_json = core::editor::update_stage_json_direct_transforms(
            m_committed.committed_stage_data_json, delta, owner.composition_adapter);
#endif
    notify_controller_state();
    if (m_dependencies.world_presentation_changed)
        m_dependencies.world_presentation_changed();
    return true;
}

#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
bool FocusedPreviewPresenter::apply_stage_transient_patch(
    const core::editor::StageTransientPatchRequest& request)
{
    auto& state = m_committed;
    const auto& owner = state.owner;
    if (state.static_only || owner.kind != FocusedContentKind::Stage || owner.room_adapter ||
        std::ranges::any_of(state.adapter_flags, [](bool flag) { return flag; }) || m_candidate ||
        m_non_room_candidate || !state.snapshot || !state.snapshot->stages ||
        state.committed_stage_data_json.empty() ||
        owner.project_instance_id != request.project_instance_id ||
        owner.record_id != request.record_id || owner.revision != request.base_revision ||
        request.generation == 0 || request.generation != state.sample_generation ||
        request.generation != m_latest_apply_sequence ||
        request.request_seq <= state.transient_request_seq ||
        state.resource_stage_generation != m_resource_generation)
        return false;
    const auto source_generation = m_dependencies.assets.source_generation_on_owner();
    if (source_generation.value != state.leased_source_generation)
        return false;
    auto decoded = core::editor::decode_patched_stage_preview_document(
        state.committed_stage_data_json, request, owner.composition_adapter);
    if (!decoded)
        return false;
    core::editor::FocusedEditorDocumentRequest synthetic;
    synthetic.apply_sequence = owner.apply_sequence;
    synthetic.project_instance_id = owner.project_instance_id;
    synthetic.resource_stage_generation = state.resource_stage_generation;
    synthetic.kind = core::editor::FocusedEditorDocumentKind::Stage;
    synthetic.record_id = owner.record_id;
    synthetic.revision = owner.revision;
    synthetic.resource_revision = state.manifest_resource_revision;
    synthetic.resources = state.manifest_resources;
    synthetic.room_adapter = false;
    synthetic.composition_adapter = owner.composition_adapter;
    synthetic.static_only = false;
    std::vector<core::editor::TypedFocusedRoomLayoutDefinition> mounted_layouts;
    auto prepared = prepare_stage_state(synthetic, decoded.value(), mounted_layouts, std::nullopt,
                                        std::nullopt, true);
    if (!prepared)
        return false;
    auto prepared_state_holder = std::move(*prepared.value_if());
    auto& prepared_state = *prepared_state_holder;
    if (!prepared_state.materials || !prepared_state.snapshot || !prepared_state.snapshot->stages ||
        !same_layout_mounts(*state.snapshot->stages, *prepared_state.snapshot->stages)) {
        release_state(prepared_state);
        return false;
    }
    auto asset_requests = build_asset_requests(synthetic, *prepared_state.materials,
                                               source_generation, &prepared_state);
    if (!asset_requests) {
        release_state(prepared_state);
        return false;
    }
    std::set<assets::AssetCacheKey> keys;
    for (const auto& descriptor : *asset_requests.value_if())
        keys.insert(descriptor.cache_key);
    const auto controller_attachments =
        focused_controller_attachments(*prepared_state.snapshot->stages);
    const bool compatible =
        std::ranges::equal(
            state.snapshot->stages->stages, prepared_state.snapshot->stages->stages,
            [](const core::MountedStage& old_stage, const core::MountedStage& new_stage) {
                return old_stage.key == new_stage.key && old_stage.stage == new_stage.stage &&
                       old_stage.space == new_stage.space;
            }) &&
        controller_attachments == state.controller_attachments &&
        std::ranges::includes(state.leased_asset_keys, keys);
    if (!compatible) {
        release_state(prepared_state);
        return false;
    }
    const auto* frame = m_dependencies.stage.frame();
    if (!frame) {
        release_state(prepared_state);
        return false;
    }
    constexpr std::uint64_t k_transient_revision_base = std::uint64_t{1} << 62;
    const auto next_counter = state.transient_revision_counter + 1;
    auto transient_snapshot = *prepared_state.snapshot;
    transient_snapshot.revision =
        core::PresentationSnapshotRevision::from_number(k_transient_revision_base + next_counter);
    auto publication = transient_snapshot;
    if (m_controller_host && m_controller_mode != core::editor::FocusedControllerMode::Neutral)
        publication.stages = m_controller_host->compose_transients(publication.stages);
    auto reconciled = m_dependencies.stage.reconcile_focused_in_place(
        publication, frame->viewport, m_dependencies.admit_live_stage);
    release_state(prepared_state);
    if (!reconciled)
        return false;
    state.transient_revision_counter = next_counter;
    state.transient_request_seq = request.request_seq;
    state.transient_snapshot = std::move(transient_snapshot);
    state.has_transient_patch = true;
    if (m_dependencies.world_presentation_changed)
        m_dependencies.world_presentation_changed();
    return true;
}

bool FocusedPreviewPresenter::clear_stage_transient_patch(
    const core::editor::StageTransientClearRequest& request)
{
    auto& state = m_committed;
    const auto& owner = state.owner;
    if (state.static_only || owner.kind != FocusedContentKind::Stage || owner.room_adapter ||
        std::ranges::any_of(state.adapter_flags, [](bool flag) { return flag; }) || m_candidate ||
        m_non_room_candidate || !state.snapshot || !state.snapshot->stages ||
        owner.project_instance_id != request.project_instance_id ||
        owner.record_id != request.record_id || owner.revision != request.base_revision ||
        request.generation == 0 || request.generation != state.sample_generation ||
        request.generation != m_latest_apply_sequence ||
        request.request_seq <= state.transient_request_seq ||
        state.resource_stage_generation != m_resource_generation)
        return false;
    if (!state.has_transient_patch) {
        state.transient_request_seq = request.request_seq;
        return true;
    }
    const auto* frame = m_dependencies.stage.frame();
    if (!frame)
        return false;
    auto publication = *state.snapshot;
    if (m_controller_host && m_controller_mode != core::editor::FocusedControllerMode::Neutral)
        publication.stages = m_controller_host->compose_transients(publication.stages);
    auto reconciled = m_dependencies.stage.reconcile_focused_in_place(
        publication, frame->viewport, m_dependencies.admit_live_stage);
    if (!reconciled)
        return false;
    state.transient_request_seq = request.request_seq;
    state.has_transient_patch = false;
    state.transient_snapshot.reset();
    if (m_dependencies.world_presentation_changed)
        m_dependencies.world_presentation_changed();
    return true;
}
#endif

const RealizedStageFrame::RealizedStageSimulation&
FocusedPreviewPresenter::SimulationTransport::inspected(const RealizedStageFrame& frame) const
{
    return std::next(frame.simulations.begin(), std::min(surface, frame.simulations.size() - 1))
        ->second;
}

FocusedPreviewPresenter::SimulationTransport& FocusedPreviewPresenter::simulation_transport()
{
    const auto generation = m_committed.sample_generation;
    if (m_simulation_transport.generation != generation) {
        m_simulation_transport = {};
        m_simulation_transport.generation = generation;
        m_simulation_transport.running = !m_committed.sample_time_ms.has_value();
    }
    return m_simulation_transport;
}

bool FocusedPreviewPresenter::control_simulation(
    const core::editor::FocusedSimulationRequest& request)
{
    auto& transport = simulation_transport();
    const auto* frame = m_dependencies.stage.frame();
    if (!frame || frame->simulations.empty() || m_committed.static_only ||
        m_committed.owner.kind != FocusedContentKind::Stage || m_committed.owner.room_adapter ||
        request.generation == 0 || request.generation != transport.generation)
        return false;
    using Action = core::editor::FocusedSimulationRequest::Action;
    switch (request.action) {
    case Action::Play:
        transport.running = true;
        transport.pending_steps = 0;
        break;
    case Action::Pause:
        transport.running = false;
        transport.pending_steps = 0;
        for (auto& [_, sim] : frame->simulations)
            if (sim.cell)
                sim.cell->impulses = {};
        break;
    case Action::Restart:
        m_dependencies.stage.reset_simulations();
        break;
    case Action::Step:
        if (transport.running || transport.pending_steps == UINT8_MAX)
            return false;
        ++transport.pending_steps;
        break;
    case Action::Speed:
        transport.speed = static_cast<float>(request.value.value_or(1));
        break;
    case Action::Seed:
        transport.seed.reset();
        if (request.value)
            transport.seed = static_cast<std::uint32_t>(*request.value);
        m_dependencies.stage.reset_simulations();
        break;
    case Action::Prewarm:
        transport.prewarm.reset();
        if (request.value)
            transport.prewarm = static_cast<std::uint16_t>(*request.value);
        m_dependencies.stage.reset_simulations();
        break;
    case Action::View: {
        const auto& sim = transport.inspected(*frame);
        const auto max_view = sim.config.attachment_count + (sim.particles ? 1 : 0);
        if (request.value.value_or(0) > max_view)
            return false;
        transport.view = static_cast<std::uint8_t>(request.value.value_or(0));
        break;
    }
    case Action::Surface: {
        const auto index = static_cast<std::size_t>(request.value.value_or(0));
        if (index >= frame->simulations.size())
            return false;
        transport.surface = index;
        transport.view = 0;
        break;
    }
    case Action::Burst: {
        const auto entry = std::next(frame->simulations.begin(),
                                     std::min(transport.surface, frame->simulations.size() - 1));
        return entry->second.particles &&
               stage_detail::request_particle_burst(*frame, entry->first);
    }
    case Action::Impulse: {
        const auto entry = std::next(frame->simulations.begin(),
                                     std::min(transport.surface, frame->simulations.size() - 1));
        const auto& sim = entry->second;
        if (!sim.cell || sim.cell->needs_reset)
            return false;
        if (sim.particles && !sim.config.pointer_brush) {
            bool world = false;
            Vec3 center{};
            if (frame->snapshot) {
                for (const auto& stage : frame->snapshot->stages) {
                    const auto node = std::ranges::find(stage.nodes, entry->first,
                                                        &core::MountedStageNode::occurrence);
                    if (node == stage.nodes.end())
                        continue;
                    world = stage.space == core::StageSpace::World3D;
                    if (!sim.particles->emitter.local_space) {
                        if (const auto driven =
                                frame->reactive_emitter_transforms.find(entry->first);
                            driven != frame->reactive_emitter_transforms.end()) {
                            const auto& m = driven->second;
                            center = Vec3{m[12], m[13], m[14]};
                        } else if (const auto evaluated =
                                       core::evaluate_stage(stage, frame->snapshot->desired,
                                                            frame->ambient_samples.eval)) {
                            const auto idx =
                                static_cast<std::size_t>(std::distance(stage.nodes.begin(), node));
                            const auto& m = evaluated.value()[idx].transform.world;
                            center = Vec3{m[12], m[13], m[14]};
                        }
                    }
                    break;
                }
            }
            // Without pointerBrush bounds, impulses arrive in simulation space directly.
            const float radius = world ? 20.f : 1000.f;
            const float strength = world ? 4.f : 120.f;
            sim.cell->impulses.push({center.x, center.y, center.z, radius},
                                    {0.f, 0.f, 0.f, strength});
        } else if (sim.particles) {
            sim.cell->impulses.push({0.5f, 0.5f, 0.5f, 1.f}, {0.f, 0.f, 0.f, 0.f});
        } else {
            sim.cell->impulses.push({0.5f, 0.5f, 0.1f, 1.f}, {0.f, 0.f, 0.f, 0.f});
        }
        break;
    }
    }
    return true;
}

namespace {

core::Result<core::StageOccurrences, core::Diagnostics> project_dialogue_speaker(
    const core::CompiledProject& project, const core::SpatialDefinitions& definitions,
    const std::vector<core::RoomStageMount>& mounts, const core::StageOccurrences& previous,
    const core::RoomId& room_id, const core::StageCastExpressionSample* expression)
{
    using Result = core::Result<core::StageOccurrences, core::Diagnostics>;
    auto session = core::SessionState::create(project);
    if (!session)
        return Result::failure(std::move(session).error());
    runtime::RuntimeWorld world(project, session.value());
    const core::PresentationOwner owner =
        core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)};
    const auto& stage = project.spatial()->stages.begin()->second;
    const core::RoomStageResolveDraft draft{
        stage.id, mounts.front().slot, {}, {stage.cast.front().id}};
    auto cast = core::build_stage_cast_visuals(project, world, session.value(), owner,
                                               std::span{&draft, 1}, expression);
    if (!cast)
        return Result::failure(std::move(cast).error());
    const core::PresentationLoweringDraft presentation;
    const core::RoomStageSource source{.owner = owner,
                                       .room = room_id,
                                       .definition = project.find_room(room_id),
                                       .presentation = presentation,
                                       .overlays = {},
                                       .mounts = mounts,
                                       .stage_drafts = std::span{&draft, 1},
                                       .stage_cast = cast.value()};
    return core::RoomStageProjection::prepare(previous, project, world, session.value(), {source},
                                              definitions);
}

} // namespace

core::Result<std::unique_ptr<FocusedPreviewPresenter::FocusedState>, core::Diagnostics>
FocusedPreviewPresenter::prepare_dialogue_speech_state(
    const core::editor::FocusedEditorDocumentRequest& request,
    const core::editor::TypedEditorStagePreviewDocument& document,
    std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& mounted_layouts)
{
    using Result = core::Result<std::unique_ptr<FocusedState>, core::Diagnostics>;
    const auto invalid = [] {
        return Result::failure({error("editor_preview.dialogue_speech_invalid",
                                      "Invalid focused Dialogue speech document.")});
    };
    const auto& speaker = document.character_preview;
    const auto count = speaker ? 2u : 1u;
    if (request.static_only || request.room_adapter || request.composition_adapter ||
        !document.text_style_playback || document.sample_time_ms != 0 || document.controllers ||
        !document.layouts.empty() || !document.definitions->compositions.empty() ||
        document.definitions->stages.size() != count || document.mounts.size() != count ||
        document.model_preview_fades ||
        document.spring_bone_preview != core::editor::FocusedSpringBonePreview::Neutral)
        return invalid();
    const auto unadmitted_node = [](const core::StageNode& node) {
        return !node.children.empty() || node.composition || !node.motion.empty() ||
               node.attachments.size() > 1;
    };
    const auto text = document.definitions->stages.find(document.mounts.back().stage);
    if (text == document.definitions->stages.end() ||
        text->second.space != core::StageSpace::Canvas2D || !text->second.cast.empty() ||
        text->second.nodes.size() != 2 ||
        std::ranges::any_of(text->second.nodes, unadmitted_node) ||
        text->second.nodes.front().attachments.size() != 1 ||
        text->second.nodes.back().attachments.size() != 1 ||
        !std::holds_alternative<core::Camera>(text->second.nodes.front().attachments.front()))
        return invalid();
    const auto* attachment =
        std::get_if<core::StageText>(&text->second.nodes.back().attachments.front());
    if (!attachment)
        return invalid();
    const auto& content = attachment->content;
    std::optional<core::DisplayedTextMap> map;
    if (const auto* literal = std::get_if<core::InlineText>(&content.source))
        map = core::DisplayedTextMap::identity(literal->value, content.markup);
    else if (const auto* message = std::get_if<core::MessageRef>(&content.source);
             message && document.localization) {
        const core::MessageRealizer realizer(*document.localization);
        map = core::DisplayedTextMap::message(
            realizer, {message->id, document.localization->default_locale, {}, content.markup});
    }
    if (!map)
        return invalid();

    FocusedDialogueSpeech dialogue{.text = std::move(*map),
                                   .speaker_project = speaker ? speaker->project : nullptr,
                                   .definitions = document.definitions};
    std::optional<core::StageOccurrences> projected;
    if (speaker) {
        const auto room = core::RoomId::create(request.record_id);
        const auto* spatial = speaker->project->spatial();
        if (!room || !speaker->project->find_room(room.value()) || !spatial ||
            spatial->stages.size() != 1 || !spatial->compositions.empty() || speaker->gesture ||
            speaker->speech_level)
            return invalid();
        const auto stage = spatial->stages.find(document.mounts.front().stage);
        const auto actor_stage = document.definitions->stages.find(document.mounts.front().stage);
        if (stage == spatial->stages.end() || stage->second.cast.size() != 1 ||
            stage->second.cast.front().character != speaker->character ||
            stage->first == text->first || actor_stage == document.definitions->stages.end())
            return invalid();
        const auto& actor_nodes = actor_stage->second.nodes;
        if (actor_nodes.size() < 2 || actor_nodes.size() > 4 ||
            std::ranges::any_of(actor_nodes, [&](const auto& node) {
                return unadmitted_node(node) ||
                       (!node.attachments.empty() &&
                        !std::holds_alternative<core::Camera>(node.attachments.front()) &&
                        !std::holds_alternative<core::Light>(node.attachments.front()));
            }))
            return invalid();
        for (const auto& mount : document.mounts)
            dialogue.mounts.push_back({mount.slot, mount.stage});
        auto result = project_dialogue_speaker(*dialogue.speaker_project, *dialogue.definitions,
                                               dialogue.mounts, m_committed.occurrences,
                                               room.value(), nullptr);
        if (!result)
            return Result::failure(std::move(result).error());
        projected = std::move(result).value();
    }
    auto prepared =
        prepare_stage_state(request, document, mounted_layouts, std::nullopt, std::move(projected));
    if (prepared)
        prepared.value()->dialogue_speech = std::move(dialogue);
    return prepared;
}

bool FocusedPreviewPresenter::sample_dialogue_speech(
    const core::editor::FocusedPreviewSampleTimeRequest& request)
{
    using Request = core::editor::FocusedPreviewSampleTimeRequest;
    auto& state = m_committed;
    auto& dialogue = *state.dialogue_speech;
    if (!request.dialogue_speech_scrub || !request.sample_time_ms ||
        *request.sample_time_ms > core::prepared_speech_max_duration_ms || !request.reveal_mode ||
        request.text_playback_action != Request::TextPlaybackAction::Sample ||
        request.video_target_node_path || request.speech_audition)
        return false;

    const auto& scrub = *request.dialogue_speech_scrub;
    const core::compiled::CharacterDefinition* character = nullptr;
    if (dialogue.speaker_project) {
        const auto& stage = dialogue.speaker_project->spatial()->stages.begin()->second;
        character = dialogue.speaker_project->find_character(stage.cast.front().character);
    }
    core::DialogueSpeechSample sample;
    if (scrub.voice) {
        std::vector<core::PlacedDialogueExpression> expressions;
        if (character)
            for (const auto& cue : scrub.expressions) {
                if (std::ranges::find(character->expressions, cue.expression_id,
                                      &core::compiled::CharacterExpression::id) ==
                    character->expressions.end())
                    continue;
                expressions.push_back({&cue,
                                       {core::DialogueCuePlacementKind::SpeakerExpression,
                                        cue.position.start, cue.position.end, cue.position.order}});
            }
        const auto& voice = *scrub.voice;
        const auto mode = *request.reveal_mode == Request::RevealMode::Ordinary
                              ? core::DialogueSpeechRevealMode::Ordinary
                          : *request.reveal_mode == Request::RevealMode::Instant
                              ? core::DialogueSpeechRevealMode::Instant
                              : core::DialogueSpeechRevealMode::ClickAhead;
        sample = core::evaluate_dialogue_speech(
            dialogue.text,
            {voice.start, std::uint64_t{voice.start} + voice.length, voice.length, voice.markers},
            expressions, *request.sample_time_ms, mode);
    }
    const auto* cue = sample.expression();
    const auto expression =
        cue ? std::optional(std::pair{cue->expression_id, cue->expression_weight}) : std::nullopt;
    if (character && expression != dialogue.expression) {
        const auto* frame = m_dependencies.stage.frame();
        if (!frame || !state.snapshot)
            return false;
        const auto choice =
            expression ? std::optional(core::StageCastExpressionSample{
                             character->identity.id, expression->first, expression->second})
                       : std::nullopt;
        auto projected = project_dialogue_speaker(
            *dialogue.speaker_project, *dialogue.definitions, dialogue.mounts, state.occurrences,
            decoded_id<core::RoomId>(state.owner.record_id), choice ? &*choice : nullptr);
        if (!projected)
            return false;
        auto publication = *state.snapshot;
        publication.revision =
            core::PresentationSnapshotRevision::from_number(++m_dialogue_sample_revision);
        publication.stages =
            std::make_shared<const core::StageSnapshot>(projected.value().snapshot());
        if (!m_dependencies.stage.reconcile_focused_in_place(publication, frame->viewport,
                                                             m_dependencies.admit_live_stage))
            return false;
        state.occurrences = std::move(projected).value();
        state.snapshot = std::move(publication);
        dialogue.expression = expression;
        if (m_dependencies.world_presentation_changed)
            m_dependencies.world_presentation_changed();
    }
    return m_dependencies.stage.set_focused_preview_sample_time(request.sample_time_ms) &&
           m_dependencies.stage.set_focused_text_graphemes(sample.revealed_graphemes);
}

bool FocusedPreviewPresenter::set_sample_time(
    const core::editor::FocusedPreviewSampleTimeRequest& request)
{
    auto& state = m_committed;
    const bool model_room = state.owner.room_adapter && state.world &&
                            std::ranges::any_of(state.world->cast, [](const auto& cast) {
                                return cast.visual.model_3d;
                            });
    if (state.static_only || m_candidate || m_non_room_candidate ||
        state.owner.kind != FocusedContentKind::Stage ||
        (state.owner.room_adapter && !model_room) || request.generation == 0 ||
        request.generation != state.sample_generation ||
        request.generation != m_latest_apply_sequence ||
        request.request_seq <= state.sample_request_seq)
        return false;
    if (state.dialogue_speech) {
        if (!sample_dialogue_speech(request))
            return false;
        state.sample_request_seq = request.request_seq;
        state.sample_time_ms = request.sample_time_ms;
        return true;
    }
    if (request.dialogue_speech_scrub)
        return false;
    std::optional<core::SpeechVoiceSample> speech;
    if (request.speech_audition) {
        if (!state.character_audition || !request.sample_time_ms ||
            request.video_target_node_path || request.reveal_mode ||
            request.text_playback_action !=
                core::editor::FocusedPreviewSampleTimeRequest::TextPlaybackAction::Sample)
            return false;
        const auto& audition = *request.speech_audition;
        speech = core::SpeechVoiceSample{
            audition.rms, core::sample_viseme_track(audition.window, *request.sample_time_ms)};
    }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (request.sample_time_ms)
        stop_audio_audition();
#endif
    reset_controller_preview();
    using Action = core::editor::FocusedPreviewSampleTimeRequest::TextPlaybackAction;
    using RevealMode = core::editor::FocusedPreviewSampleTimeRequest::RevealMode;
    if (state.world_catalog.text_style_playback) {
        const bool reveal_complete = request.reveal_mode == RevealMode::Instant ||
                                     request.reveal_mode == RevealMode::ClickAhead;
        if (!request.sample_time_ms ||
            (request.text_playback_action == Action::Replay && *request.sample_time_ms != 0) ||
            !m_dependencies.stage.sample_focused_text_playback(
                *request.sample_time_ms,
                request.text_playback_action == Action::Sample ||
                    request.text_playback_action == Action::Replay,
                request.text_playback_action == Action::Click, reveal_complete))
            return false;
    } else {
        if (request.text_playback_action != Action::Sample || request.reveal_mode.has_value())
            return false;
        if (!request.video_target_node_path && request.sample_time_ms)
            m_dependencies.stage.set_focused_model_live(false);
        if (!m_dependencies.stage.set_focused_preview_sample_time(request.sample_time_ms,
                                                                  request.video_target_node_path,
                                                                  speech ? &*speech : nullptr))
            return false;
        if (!request.video_target_node_path && !request.sample_time_ms)
            m_dependencies.stage.set_focused_model_live(true);
    }
    state.sample_request_seq = request.request_seq;
    // Playing one video parks only that video. The Stage playhead does not move.
    if (!request.video_target_node_path) {
        state.sample_time_ms = request.sample_time_ms;
        auto& transport = simulation_transport();
        transport.running = !request.sample_time_ms.has_value();
        transport.pending_steps = 0;
    }
    return true;
}

core::Result<void, core::Diagnostics>
FocusedPreviewPresenter::publish_controller_snapshot(const core::StageSnapshot& snapshot)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* frame = m_dependencies.stage.frame();
    if (!frame || !m_committed.snapshot)
        return Result::failure({error("editor_preview.controller_frame_missing",
                                      "No committed Controller preview frame.")});
    auto publication = *m_committed.snapshot;
    publication.stages = std::make_shared<const core::StageSnapshot>(snapshot);
    auto reconciled = m_dependencies.stage.reconcile(publication, frame->viewport,
                                                     m_dependencies.admit_live_stage);
    if (!reconciled)
        return Result::failure(std::move(reconciled).error());
    if (reconciled.value() && m_dependencies.world_presentation_changed)
        m_dependencies.world_presentation_changed();
    return Result::success();
}

void FocusedPreviewPresenter::notify_controller_state() const
{
    if (m_dependencies.controller_state_changed && m_committed.sample_generation)
        m_dependencies.controller_state_changed(m_committed.sample_generation, m_controller_mode,
                                                m_controller_settlement);
}

void FocusedPreviewPresenter::present_preview_acoustics(core::StageAcousticFrame frame,
                                                        const core::RuntimeClockUpdate& clock)
{
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (m_stage_audition) {
        core::Diagnostics diagnostics;
        if (!m_stage_audition->present(frame, clock, diagnostics))
            stop_audio_audition();
        if (!diagnostics.empty())
            m_dependencies.report(std::move(diagnostics));
    }
#else
    (void)clock;
#endif
    if (m_controller_audio)
        m_controller_audio->voices().present_acoustics(std::move(frame), std::nullopt);
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
const core::StageAcousticFrame* FocusedPreviewPresenter::audition_acoustics() const noexcept
{
    return m_stage_audition ? m_stage_audition->acoustics() : nullptr;
}

std::string_view FocusedPreviewPresenter::audition_state(const core::MountedStageNode& node,
                                                         bool video) const
{
    if (video) {
        const auto audible = core::audible_stage_video(node.attachments);
        if (audible) {
            const auto prepared =
                std::ranges::find(m_committed.world_catalog.prepared_videos, audible->video->video,
                                  &core::PreparedVideo::asset);
            if (prepared == m_committed.world_catalog.prepared_videos.end())
                return "Soundtrack unavailable while the video is preparing";
            if (prepared->no_source_audio)
                return "This video has no audio track";
            if (audible->video->speed != 1)
                return "Muted outside 1×";
        }
    }
    return m_stage_audition ? m_stage_audition->playback_state(node.occurrence, video)
                            : "Audition off";
}

void FocusedPreviewPresenter::stop_audio_audition() noexcept { m_stage_audition.reset(); }

bool FocusedPreviewPresenter::set_audio_audition(std::uint64_t generation,
                                                 core::editor::FocusedAudioAction action,
                                                 std::optional<core::StageOccurrenceId> occurrence,
                                                 bool workspace, core::StageViewOverrides views)
{
    using Action = core::editor::FocusedAudioAction;
    if (action == Action::Stop) {
        stop_audio_audition();
        return true;
    }
    const auto* frame = m_dependencies.stage.frame();
    auto& state = m_committed;
    if (!frame || !frame->snapshot || state.static_only || state.hotspot_focus ||
        state.dialogue_speech || !generation || generation != state.sample_generation ||
        generation != m_latest_apply_sequence || !m_dependencies.controller_audio ||
        !m_dependencies.enable_controller_audio)
        return false;
    const core::MountedStageNode* selected = nullptr;
    if (occurrence)
        for (const auto& stage : frame->snapshot->stages) {
            const auto node =
                std::ranges::find(stage.nodes, *occurrence, &core::MountedStageNode::occurrence);
            if (node != stage.nodes.end()) {
                selected = &*node;
                break;
            }
        }
    const auto* source = selected ? core::stage_audio_source(selected->attachments) : nullptr;
    if (action == Action::Trigger || action == Action::Restart) {
        const auto mode = action == Action::Trigger ? core::AudioSourcePlayback::OneShot
                                                    : core::AudioSourcePlayback::Interval;
        if (!m_stage_audition || !source || source->playback != mode)
            return false;
        return m_stage_audition->request(action, *occurrence);
    }
    if ((action == Action::SoloSource && !source) ||
        (action == Action::SoloVideo &&
         (!selected || !core::audible_stage_video(selected->attachments))))
        return false;
    auto enabled = m_dependencies.enable_controller_audio();
    if (!enabled) {
        m_dependencies.report({std::move(enabled).error()});
        return false;
    }

    if (!m_dependencies.stage.resume_focused_video_samples(
            action == Action::SoloVideo ? occurrence : std::nullopt))
        return false;
    m_dependencies.stage.set_focused_model_live(true);
    state.sample_time_ms.reset();

    auto mix = *frame->snapshot;
    if (action != Action::Play)
        for (auto& stage : mix.stages)
            for (auto& node : stage.nodes) {
                const auto audible = core::audible_stage_video(node.attachments);
                const bool video_only =
                    action == Action::SoloVideo && node.occurrence == occurrence;
                const bool source_only =
                    action == Action::SoloSource && node.occurrence == occurrence;
                if (audible && !video_only)
                    std::erase_if(node.attachments, [](const auto& attachment) {
                        return std::holds_alternative<core::Visual>(attachment);
                    });
                for (auto& attachment : node.attachments)
                    if (auto* audio = std::get_if<core::AudioSource>(&attachment))
                        audio->playing = source_only;
            }
    stop_audio_audition();
    m_stage_audition =
        std::make_unique<StageAudition>(*m_dependencies.controller_audio, m_dependencies.assets,
                                        std::move(mix), state, workspace, std::move(views));
    return true;
}
#endif

void FocusedPreviewPresenter::reset_controller_preview()
{
    using Mode = core::editor::FocusedControllerMode;
    if (!m_controller_host && m_controller_mode == Mode::Neutral)
        return;
    m_controller_host.reset();
    m_controller_audio.reset();
    if (m_controller_queries)
        m_controller_queries->close();
    m_controller_queries.reset();
    m_controller_mode = Mode::Neutral;
    m_controller_settlement.reset();
    m_controller_clock.reset();
    m_dependencies.stage.set_controller_samples({});
    m_dependencies.stage.set_focused_model_live(false);
#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
    m_committed.has_transient_patch = false;
    m_committed.transient_snapshot.reset();
#endif
    if (m_committed.snapshot) {
        auto restored = publish_controller_snapshot(m_committed.occurrences.snapshot());
        if (!restored)
            m_dependencies.report(std::move(restored).error());
        // Clear live playback epochs before returning to the authored sample.
        (void)m_dependencies.stage.set_focused_preview_sample_time(0);
        (void)m_dependencies.stage.set_focused_preview_sample_time(m_committed.sample_time_ms);
    }
    notify_controller_state();
}

bool FocusedPreviewPresenter::set_controller_mode(
    const core::editor::FocusedControllerRequest& request)
{
    using Mode = core::editor::FocusedControllerMode;
    using Action = core::editor::FocusedControllerRequest::Action;
    auto& state = m_committed;
    if (state.static_only || state.hotspot_focus || !state.snapshot || m_candidate ||
        m_non_room_candidate || request.generation == 0 ||
        request.generation != m_latest_apply_sequence ||
        request.generation != state.sample_generation ||
        request.request_seq <= state.controller_request_seq ||
        (request.action != Action::Play && request.inputs))
        return false;
    const auto& base = state.occurrences.snapshot();
    bool has_model = false, has_controller_attachment = false;
    for (const auto& stage : base.stages)
        for (const auto& node : stage.nodes)
            for (const auto& attachment : node.attachments) {
                has_model |= std::holds_alternative<core::Model>(attachment);
                has_controller_attachment |=
                    std::holds_alternative<core::StageControllerAttachment>(attachment);
            }
    if (!has_controller_attachment && has_model && !state.owner.room_adapter) {
        if (request.inputs && !request.inputs->empty())
            return false;
        if (request.action == Action::Reset) {
            reset_controller_preview();
        } else if (request.action == Action::Pause) {
            if (m_controller_mode != Mode::LivePlay)
                return false;
            m_controller_mode = Mode::LivePaused;
        } else {
            if (m_controller_mode == Mode::Neutral) {
                m_controller_clock.reset();
                (void)m_dependencies.stage.set_focused_preview_sample_time(0);
                (void)m_dependencies.stage.set_focused_preview_sample_time(std::nullopt);
                m_dependencies.stage.set_focused_model_live(true);
            }
            m_controller_mode = Mode::LivePlay;
        }
        state.controller_request_seq = request.request_seq;
        notify_controller_state();
        return true;
    }
    if (!state.controllers)
        return false;
    if (request.action == Action::Reset) {
        reset_controller_preview();
    } else if (request.action == Action::Pause) {
        if (!m_controller_host)
            return false;
        m_controller_host->clear_input();
        m_controller_mode = Mode::LivePaused;
    } else if (m_controller_host && !request.inputs && !m_controller_settlement) {
        m_controller_mode = Mode::LivePlay;
    } else {
        const auto& base = state.occurrences.snapshot();
        const core::MountedStageNode* primary = nullptr;
        const core::StageActivityContract* contract = nullptr;
        bool has_controller = false;
        for (const auto& stage : base.stages)
            for (const auto& node : stage.nodes)
                for (const auto& attachment : node.attachments)
                    if (const auto* controller =
                            std::get_if<core::StageControllerAttachment>(&attachment)) {
                        has_controller = true;
                        if (!state.owner.room_adapter && controller->activity_contract &&
                            node.key.address.composition_instances.empty()) {
                            if (primary)
                                return false;
                            primary = &node;
                            contract = &*controller->activity_contract;
                        }
                    }
        if (!has_controller)
            return false;
        const auto inputs = request.inputs.value_or(core::CompositionInputs{});
        if ((!contract && !inputs.empty()) ||
            (contract && inputs.size() != contract->inputs.size()))
            return false;
        const auto& catalog = state.controllers->catalog;
        if (contract) {
            core::CompositionAssetKinds kinds;
            for (const auto& asset : catalog.assets)
                kinds.emplace(asset.id, asset.kind);
            for (const auto& [name, type] : contract->inputs) {
                const auto found = inputs.find(name);
                if (found == inputs.end())
                    return false;
                auto validated = core::validate_composition_value(type, found->second,
                                                                  "/inputs/" + name, &kinds);
                if (!validated) {
                    m_dependencies.report(std::move(validated).error());
                    return false;
                }
            }
        }
        reset_controller_preview();
        if (!state.controller_audio_paths.empty() && m_dependencies.controller_audio &&
            m_dependencies.enable_controller_audio) {
            auto enabled = m_dependencies.enable_controller_audio();
            if (enabled)
                m_controller_audio = std::make_unique<ControllerAudio>(
                    *m_dependencies.controller_audio, m_dependencies.assets,
                    state.controller_audio_paths);
            else
                m_dependencies.report({std::move(enabled).error()});
        }
        auto host = std::make_unique<StageControllerHost>();
        auto initialized = host->initialize_preview(
            catalog, m_dependencies.assets, m_dependencies.controller_debug_sink, {},
            [this](const core::StageSnapshot& snapshot) {
                return publish_controller_snapshot(snapshot);
            },
            [this](core::StageOccurrenceId owner, const core::AssetId& asset,
                   core::LayoutClockDomain clock, double gain, double pan,
                   const std::optional<core::ControllerSfxSpatial>& spatial) {
                if (!m_controller_audio)
                    return core::Result<void, core::Diagnostic>::failure(
                        error("stage.sfx_asset_unavailable", "Preview SFX is unavailable."));
                return m_controller_audio->voices().play_controller_sfx(owner, asset, clock, gain,
                                                                        pan, spatial);
            },
            [this](core::StageOccurrenceId owner) {
                if (m_controller_audio)
                    m_controller_audio->voices().retire_controller(owner);
            });
        if (!initialized) {
            m_controller_audio.reset();
            m_dependencies.report(script_error(initialized.error()));
            return false;
        }
        host->set_outputs(&m_controller_outputs);
        host->set_stage_impulse_sink([this](core::StageOccurrenceId node,
                                            const core::StageImpulse& impulse) {
            m_dependencies.stage.inject_stage_impulse(node, impulse, m_controller_clock.current());
        });
        host->set_particle_burst_sink([this](core::StageOccurrenceId node, std::uint32_t count) {
            m_dependencies.stage.trigger_particle_burst(node, count);
        });
        host->set_character_blink_trigger([this](core::StageOccurrenceId node) {
            return m_dependencies.stage.trigger_character_blink(node);
        });
        host->set_model_pose_lookup(
            [this](core::StageOccurrenceId id) -> std::shared_ptr<const core::ModelPoseInputs> {
                const auto* frame = m_dependencies.stage.frame();
                if (!frame)
                    return {};
                const auto& inputs = frame->ambient_samples.eval.model_pose_inputs;
                const auto found = inputs.find(id);
                return found == inputs.end() ? nullptr : found->second;
            });
        if (primary)
            host->set_preview_activity(primary->occurrence, inputs);
        const auto generation =
            runtime::CapabilityGeneration::from_number(state.owner.apply_sequence);
        if (!generation)
            return false;
        core::editor::TypedFocusedRoomLuaAdmission admission;
        const auto& queries = state.controllers->queries;
        for (const auto& variable : queries.variables)
            admission.variable_ids.push_back(variable.id);
        for (const auto& definition : queries.definitions)
            admission.definitions.push_back({definition.collection, definition.id});
        for (const auto& property : queries.properties)
            admission.properties.push_back(property.identity);
        for (const auto& location : queries.interactable_locations)
            admission.interactable_location_ids.push_back(location.interactable_id);
        m_controller_queries =
            std::make_shared<FocusedRoomQueryProvider>(admission, queries, *generation);
        m_controller_host = std::move(host);
        m_controller_clock.reset();
        m_controller_mode = Mode::LivePlay;
        (void)m_dependencies.stage.set_focused_preview_sample_time(0);
        (void)m_dependencies.stage.set_focused_preview_sample_time(std::nullopt);
        m_dependencies.stage.set_focused_model_live(true);
    }
    state.controller_request_seq = request.request_seq;
    if (m_controller_audio)
        m_controller_audio->voices().set_controller_paused(!controller_playing());
    notify_controller_state();
    return true;
}

void FocusedPreviewPresenter::accept_controller_frame(StageControllerFrameResult result)
{
    using Mode = core::editor::FocusedControllerMode;
    if (result.preview_settlement) {
        m_controller_settlement = std::move(result.preview_settlement);
        m_controller_mode = Mode::LivePaused;
        m_controller_host->clear_input();
        if (m_controller_audio)
            m_controller_audio->voices().set_controller_paused(true);
        notify_controller_state();
    }
    const auto event = [&](script::ScriptDebugSeverity severity, std::string detail) {
        if (m_dependencies.controller_debug_sink)
            m_dependencies.controller_debug_sink({severity, detail, "Controller preview", {}});
        if (m_dependencies.controller_trace_sink)
            m_dependencies.controller_trace_sink(std::move(detail));
    };
    for (const auto& diagnostic : result.diagnostics)
        event(diagnostic.severity >= core::ErrorSeverity::Error
                  ? script::ScriptDebugSeverity::Error
                  : script::ScriptDebugSeverity::Warning,
              "Generation " + std::to_string(m_committed.sample_generation) + ": " +
                  diagnostic.code + ": " + diagnostic.message);
    for (const auto& signal : result.preview_signals)
        event(script::ScriptDebugSeverity::Info,
              core::editor::encode_focused_controller_signal_text(m_committed.sample_generation,
                                                                  signal));
    // The state-change notification records the terminal settlement in Trace.
    if (result.preview_settlement && m_controller_settlement &&
        m_dependencies.controller_debug_sink)
        m_dependencies.controller_debug_sink(
            {script::ScriptDebugSeverity::Info,
             core::editor::encode_focused_controller_state_text(
                 m_committed.sample_generation, m_controller_mode,
                 m_controller_settlement->settlement, m_controller_settlement->outcome,
                 m_controller_settlement->payload),
             "Controller preview",
             {}});
    // No gameplay command or terminal input from this host is dispatched.
    m_dependencies.report(std::move(result.diagnostics));
    m_dependencies.stage.set_controller_samples(m_controller_host->samples());
    const auto base_stages =
#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
        (m_committed.has_transient_patch && m_committed.transient_snapshot &&
         m_committed.transient_snapshot->stages)
            ? m_committed.transient_snapshot->stages
            :
#endif
            m_committed.snapshot->stages;
    const auto composed = m_controller_host->compose_transients(base_stages);
    const auto* frame = m_dependencies.stage.frame();
    if (frame && frame->snapshot && *frame->snapshot == *composed)
        return;
    auto published = publish_controller_snapshot(*composed);
    if (!published) {
        m_dependencies.report(std::move(published).error());
        reset_controller_preview();
    }
}

bool FocusedPreviewPresenter::realize_controller_preview(const core::RuntimeClockUpdate& host_clock)
{
    if (!m_controller_host) {
        if (m_controller_mode == core::editor::FocusedControllerMode::Neutral)
            return false;
        const auto delta =
            std::chrono::duration<double>(host_clock.unscaled_presentation_delta).count();
        (void)m_controller_clock.advance(delta, !controller_playing(), false);
        m_dependencies.stage.realize(m_controller_clock.current());
        return true;
    }
    if (m_controller_audio) {
        core::Diagnostics diagnostics;
        if (!m_controller_audio->ready(diagnostics))
            return true; // Do not mount or advance until the admitted SFX leases are ready.
        if (!diagnostics.empty())
            m_dependencies.report(std::move(diagnostics));
    }
    const bool playing = controller_playing();
    const auto delta =
        std::chrono::duration<double>(host_clock.unscaled_presentation_delta).count();
    auto clock = m_controller_clock.advance(delta, !playing, false);
    if (playing) {
        const auto generation =
            runtime::CapabilityGeneration::from_number(m_committed.owner.apply_sequence);
        if (clock && generation && m_controller_queries) {
            runtime::RuntimeCapabilityIssuer issuer(*m_controller_queries, *generation);
            const auto* frame = m_dependencies.stage.frame();
            const auto motion = m_dependencies.stage.controller_motion_sample();
            m_controller_host->set_motion_sample(motion ? &*motion : nullptr);
            auto result = m_controller_host->advance(
                m_committed.occurrences.snapshot(), clock.value(), issuer,
                frame ? frame->ambient_samples.eval : core::StageEvaluationSamples{}, true);
            m_controller_host->set_motion_sample(nullptr);
            accept_controller_frame(std::move(result));
        }
    }
    if (!m_controller_host)
        return false;
    m_dependencies.stage.realize(m_controller_clock.current());
    return true;
}

bool FocusedPreviewPresenter::route_controller_key(core::StageControllerKey key, bool down)
{
    if (!controller_playing() || !m_controller_queries)
        return false;
    const auto generation =
        runtime::CapabilityGeneration::from_number(m_committed.owner.apply_sequence);
    if (!generation)
        return false;
    runtime::RuntimeCapabilityIssuer issuer(*m_controller_queries, *generation);
    const auto* frame = m_dependencies.stage.frame();
    const auto motion = m_dependencies.stage.controller_motion_sample();
    m_controller_host->set_motion_sample(motion ? &*motion : nullptr);
    auto result = m_controller_host->route_key(
        m_committed.occurrences.snapshot(), key, down, false, issuer,
        frame ? frame->ambient_samples.eval : core::StageEvaluationSamples{}, true);
    m_controller_host->set_motion_sample(nullptr);
    const bool consumed = result.consumed;
    accept_controller_frame(std::move(result));
    return consumed;
}

bool FocusedPreviewPresenter::route_controller_pointer(
    const WorldPointerEvent& event, const std::optional<core::SpatialHitResult>& hit)
{
    if (!controller_playing() || !m_controller_queries)
        return false;
    const auto generation =
        runtime::CapabilityGeneration::from_number(m_committed.owner.apply_sequence);
    if (!generation)
        return false;
    runtime::RuntimeCapabilityIssuer issuer(*m_controller_queries, *generation);
    const auto* frame = m_dependencies.stage.frame();
    const auto motion = m_dependencies.stage.controller_motion_sample();
    m_controller_host->set_motion_sample(motion ? &*motion : nullptr);
    auto result = m_controller_host->route_pointer(
        m_committed.occurrences.snapshot(), event, hit, false, issuer,
        frame ? frame->ambient_samples.eval : core::StageEvaluationSamples{}, true);
    m_controller_host->set_motion_sample(nullptr);
    const bool consumed = result.consumed;
    accept_controller_frame(std::move(result));
    return consumed;
}

void FocusedPreviewPresenter::update_controller_pointer(std::optional<Vec2> pointer)
{
    if (controller_playing())
        m_controller_host->update_pointer(m_committed.occurrences.snapshot(), pointer, false);
}

void FocusedPreviewPresenter::update_controller_analog(
    const core::StageControllerAnalogState& state) noexcept
{
    if (controller_playing())
        m_controller_host->update_analog(m_committed.occurrences.snapshot(), state, false);
}

void FocusedPreviewPresenter::clear_controller_input() noexcept
{
    if (m_controller_host)
        m_controller_host->clear_input();
}

void FocusedPreviewPresenter::clear_controller_analog() noexcept
{
    if (m_controller_host)
        m_controller_host->clear_analog();
}

bool FocusedPreviewPresenter::apply(core::editor::FocusedEditorDocumentRequest request)
{
    const auto reject = [&](core::Diagnostics diagnostics) {
        m_dependencies.report(diagnostics);
        m_dependencies.complete(request, "failed", diagnostics);
        return false;
    };
    if (request.static_only && request.kind == core::editor::FocusedEditorDocumentKind::Shader)
        return reject(
            {error("editor_preview.static_subject_unsupported",
                   "Static native rendering requires a supported spatial or Layout document.")});
    if (request.static_only && !m_dependencies.scripts.static_initialization_active())
        return reject({error("editor_preview.static_initialization_context",
                             "Static native rendering requires restricted Lua initialization.")});
    if (request.project_instance_id != m_project_instance_id) {
        reset_controller_preview();
        supersede_candidate();
        m_dependencies.layouts.clear_focused_preview();
        m_dependencies.stage.reset();
        if (m_dependencies.world_presentation_changed)
            m_dependencies.world_presentation_changed();
        m_dependencies.world_resources.clear();
        m_publication_scope.clear_on_owner();
        release_state(m_committed);
        release_state(m_rollback);
        m_project_instance_id = request.project_instance_id;
        m_latest_apply_sequence = 0;
        m_resource_generation = 0;
    }
    if (request.apply_sequence == 0 || request.apply_sequence <= m_latest_apply_sequence) {
        return reject({error("editor_preview.stale_apply_sequence",
                             "Focused preview apply sequence is stale or invalid.")});
    }
    m_latest_apply_sequence = request.apply_sequence;
    // Keep the superseded group's interest until the replacement has submitted
    // its requests. Otherwise a shared in-flight request can attach to a job
    // that has already been canceled, failing an otherwise valid new revision.
    std::unique_ptr<assets::MandatoryAssetRequestGroup> superseded;
    supersede_candidate(&superseded);
    if (request.resource_stage_generation < m_resource_generation) {
        return reject({error("editor_preview.stale_resource_generation",
                             "Focused preview resource generation is stale.")});
    }
    if (request.resource_stage_generation > m_resource_generation) {
        auto refreshed = m_dependencies.assets.refresh_namespace_on_owner("project");
        if (!refreshed) {
            return reject({std::move(refreshed).error()});
        }
        m_resource_generation = request.resource_stage_generation;
    }

    // The compatible Stage branch below retains its VM and playback clock.
    // Other requests still tear down the old controller before preparation.
    const bool eligible_stage =
        !request.static_only && !request.room_adapter &&
        request.kind == core::editor::FocusedEditorDocumentKind::Stage &&
        m_committed.owner.kind == FocusedContentKind::Stage && !m_committed.static_only &&
        m_committed.owner.project_instance_id == request.project_instance_id &&
        m_committed.owner.record_id == request.record_id &&
        m_committed.resource_stage_generation == request.resource_stage_generation &&
        request.resource_stage_generation == m_resource_generation && m_committed.snapshot &&
        !m_candidate && !m_non_room_candidate &&
        m_committed.owner.composition_adapter == request.composition_adapter &&
        m_committed.adapter_flags ==
            std::array{request.model_adapter, request.character_adapter, request.text_style_adapter,
                       request.material_adapter, request.dialogue_speech_adapter};
    const auto resource_signature =
        eligible_stage ? core::editor::focused_stage_resource_signature(request.data_json)
                       : std::string{};
    const bool compatible_resources =
        eligible_stage && !resource_signature.empty() &&
        resource_signature == m_committed.stage_resource_signature &&
        request.resource_revision == m_committed.manifest_resource_revision &&
        std::ranges::equal(
            request.resources, m_committed.manifest_resources, [](const auto& a, const auto& b) {
                return std::tie(a.resource_id, a.source_kind, a.logical_path, a.content_hash,
                                a.byte_size, a.kind, a.sampling, a.retain_alpha_coverage,
                                a.retain_region_mask_coverage, a.asset_id, a.width, a.height,
                                a.shader_id, a.shader_stage, a.shader_variant) ==
                       std::tie(b.resource_id, b.source_kind, b.logical_path, b.content_hash,
                                b.byte_size, b.kind, b.sampling, b.retain_alpha_coverage,
                                b.retain_region_mask_coverage, b.asset_id, b.width, b.height,
                                b.shader_id, b.shader_stage, b.shader_variant);
            });
    if (!compatible_resources)
        reset_controller_preview();

    if (request.kind != core::editor::FocusedEditorDocumentKind::Stage) {
        const auto kind = request.kind == core::editor::FocusedEditorDocumentKind::Layout
                              ? "layout-preview"
                              : "shader-preview";
        auto decoded = core::editor::decode_editor_preview_document_text(kind, request.data_json);
        if (!decoded) {
            return reject(std::move(decoded).error());
        }
        if (request.static_only) {
            const auto* layout =
                std::get_if<core::editor::TypedEditorLayoutPreviewDocument>(decoded.value_if());
            if (!layout || !layout->sample_time_ms || !layout->localization)
                return reject({error("editor_preview.static_layout_context",
                                     "Static Layout requires a fixed time and locale.")});
        }
        ShaderMaterialProject materials;
        std::visit(
            [&](const auto& document) {
                using T = std::decay_t<decltype(document)>;
                if constexpr (std::is_same_v<T, core::editor::TypedEditorLayoutPreviewDocument>) {
                    if (document.shader_materials)
                        materials = *document.shader_materials;
                } else {
                    materials = document.shader_materials;
                    if (!document.preview_material_id.empty() && !document.shader_id.empty())
                        upsert_preview_material(materials, document.preview_material_id,
                                                document.shader_id);
                }
            },
            *decoded.value_if());
        const auto source_generation = m_dependencies.assets.source_generation_on_owner();
        auto requests = build_asset_requests(request, materials, source_generation);
        if (!requests) {
            auto diagnostics = std::move(requests).error();
            m_dependencies.report(diagnostics);
            m_dependencies.complete(request, "failed", diagnostics);
            return false;
        }
        m_dependencies.bind_candidate_materials(&materials);
        auto group = std::make_unique<assets::MandatoryAssetRequestGroup>(
            m_dependencies.assets, std::move(*requests.value_if()),
            assets::MandatoryAssetGroupOptions{.show_overlay_immediately = false,
                                               .presentation_revision = std::nullopt});
        m_dependencies.bind_candidate_materials(nullptr);
        auto non_room_candidate = std::make_unique<NonRoomCandidate>();
        non_room_candidate->request = std::move(request);
        non_room_candidate->document = std::move(*decoded.value_if());
        non_room_candidate->materials = std::move(materials);
        non_room_candidate->source_generation = source_generation;
        non_room_candidate->asset_group = std::move(group);
        m_non_room_candidate = std::move(non_room_candidate);
        return true;
    }

    std::vector<core::editor::TypedFocusedRoomLayoutDefinition> mounted_layouts;
    std::unique_ptr<core::editor::TypedEditorRoomPreviewDocument> room_document;
    using PreparedResult = core::Result<std::unique_ptr<FocusedState>, core::Diagnostics>;
    auto prepared = [&]() -> PreparedResult {
        if (!request.room_adapter) {
            auto decoded = core::editor::decode_editor_stage_preview_document_text(
                request.data_json, {}, request.composition_adapter);
            if (!decoded)
                return PreparedResult::failure(std::move(decoded).error());
            if (decoded.value().inline_stage_room || request.record_id.starts_with("room:")) {
                const auto& data = decoded.value();
                if (request.composition_adapter || request.text_style_adapter ||
                    request.material_adapter || !data.inline_stage_room ||
                    !core::resolve_focused_stage_identity(*data.definitions, request.record_id) ||
                    data.mounts.front().stage.text() != request.record_id)
                    return PreparedResult::failure(
                        {error("editor_preview.inline_stage_origin",
                               "Focused inline Stage does not match its Room-owned identity.")});
            }
            if (decoded.value().text_style_playback &&
                ((!request.text_style_adapter && !request.dialogue_speech_adapter) ||
                 request.static_only))
                return PreparedResult::failure(
                    {error("editor_preview.invalid_text_playback",
                           "Interactive text playback is restricted to Text Style previews.")});
            if (request.dialogue_speech_adapter)
                return prepare_dialogue_speech_state(request, decoded.value(), mounted_layouts);
            if (request.character_adapter || decoded.value().character_preview) {
                using Result = PreparedResult;
                const auto invalid = [] {
                    return Result::failure({error("editor_preview.invalid_character_audition",
                                                  "Invalid detached Model Character preview.")});
                };
                const auto& data = decoded.value();
                const auto& audition = data.character_preview;
                if (!request.character_adapter || request.static_only || !audition ||
                    audition->character.text() != request.record_id || data.controllers ||
                    !data.layouts.empty() || data.mounts.size() != 1 ||
                    data.definitions->stages.size() != 1 || !data.definitions->compositions.empty())
                    return invalid();
                const auto& project = *audition->project;
                const auto* spatial = project.spatial();
                const auto room_id = core::RoomId::create(request.record_id);
                if (!spatial || !room_id || spatial->stages.size() != 1 ||
                    !spatial->compositions.empty())
                    return invalid();
                const auto* room = project.find_room(room_id.value());
                const auto& mount = data.mounts.front();
                const auto stage = spatial->stages.find(mount.stage);
                if (!room || stage == spatial->stages.end() ||
                    stage->second.space != core::StageSpace::World3D ||
                    stage->second.cast.size() != 1 ||
                    stage->second.cast.front().character != audition->character ||
                    stage->second.nodes.size() < 2 || stage->second.nodes.size() > 4)
                    return invalid();
                // Admit only the private camera, anchor and lights, never arbitrary
                // gameplay attachments, script Controllers or nested Compositions.
                for (const auto& node : stage->second.nodes)
                    if (!node.children.empty() || node.composition || !node.motion.empty() ||
                        node.attachments.size() > 1 ||
                        (!node.attachments.empty() &&
                         !std::holds_alternative<core::Camera>(node.attachments.front()) &&
                         !std::holds_alternative<core::Light>(node.attachments.front())))
                        return invalid();
                auto session = core::SessionState::create(project);
                if (!session)
                    return Result::failure(std::move(session).error());
                runtime::RuntimeWorld world(project, session.value());
                const core::PresentationOwner owner =
                    core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)};
                const core::RoomStageResolveDraft resolved{
                    mount.stage, mount.slot, {}, {stage->second.cast.front().id}};
                auto cast = core::build_stage_cast_visuals(project, world, session.value(), owner,
                                                           std::span{&resolved, 1});
                if (!cast)
                    return Result::failure(std::move(cast).error());
                if (cast.value().size() != 1 || !cast.value().front().actor.model ||
                    !cast.value().front().actor.model->attachment.character)
                    return invalid();
                auto& actor = cast.value().front().actor;
                actor.model->attachment.character->actor_speaking =
                    audition->speech_level.value_or(0) > 0;
                const core::PresentationLoweringDraft draft;
                const core::RoomStageSource source{.owner = owner,
                                                   .room = room_id.value(),
                                                   .definition = room,
                                                   .presentation = draft,
                                                   .overlays = {},
                                                   .mounts = {{mount.slot, mount.stage}},
                                                   .stage_drafts = std::span{&resolved, 1},
                                                   .stage_cast = cast.value()};
                auto projected = core::RoomStageProjection::prepare(
                    m_committed.occurrences, project, world, session.value(), {source}, *spatial);
                if (!projected)
                    return Result::failure(std::move(projected).error());
                auto prepared = prepare_stage_state(request, data, mounted_layouts, std::nullopt,
                                                    std::move(projected).value());
                if (!prepared)
                    return prepared;
                auto& state = *prepared.value();
                state.character_audition = FocusedCharacterAudition{audition->speech_level, {}};
                if (audition->gesture) {
                    auto operation = core::make_character_gesture_operation(
                        project, *state.snapshot, actor.key, *audition->gesture,
                        core::PresentationOperationId::from_number(1), std::nullopt, false);
                    if (!operation) {
                        release_state(state);
                        return Result::failure(std::move(operation).error());
                    }
                    if (!operation.value().model) {
                        release_state(state);
                        return invalid();
                    }
                    state.character_audition->gesture = operation.value().model;
                }
                return prepared;
            }
            if (const auto& fades = decoded.value().model_preview_fades) {
                const auto& data = decoded.value();
                const core::Model* model = nullptr;
                const auto invalid = [] {
                    return PreparedResult::failure({error("editor_preview.invalid_model_audition",
                                                          "Unexpected Model audition target.")});
                };
                if (request.static_only || request.character_adapter ||
                    request.text_style_adapter || request.material_adapter)
                    return invalid();
                if (fades->target) {
                    if (request.model_adapter)
                        return invalid();
                    const std::vector<core::StageNode>* nodes = nullptr;
                    if (request.composition_adapter) {
                        if (!data.composition_context ||
                            data.composition_context->composition.text() != request.record_id)
                            return invalid();
                        const auto composition = data.definitions->compositions.find(
                            data.composition_context->composition);
                        if (composition == data.definitions->compositions.end())
                            return invalid();
                        nodes = &composition->second.nodes;
                    } else {
                        const auto* stage = core::resolve_focused_stage_identity(*data.definitions,
                                                                                 request.record_id);
                        if (!stage || data.mounts.empty() || data.mounts.front().stage != stage->id)
                            return invalid();
                        nodes = &stage->nodes;
                    }
                    const core::StageNode* target = nullptr;
                    for (const auto& id : fades->target->terminal) {
                        const auto found = std::ranges::find(*nodes, id, &core::StageNode::id);
                        if (found == nodes->end() || found->composition)
                            return invalid();
                        target = &*found;
                        nodes = &target->children;
                    }
                    if (!target)
                        return invalid();
                    for (const auto& attachment : target->attachments)
                        if (const auto* candidate = std::get_if<core::Model>(&attachment)) {
                            if (model || candidate->character)
                                return invalid();
                            model = candidate;
                        }
                } else {
                    const auto stage_id = core::StageId::create(request.record_id);
                    const auto asset_id = core::AssetId::create(request.record_id);
                    if (!request.model_adapter || !stage_id || !asset_id ||
                        data.definitions->stages.size() != 1 ||
                        !data.definitions->stages.contains(stage_id.value()) ||
                        data.mounts.size() != 1 || data.mounts.front().stage != stage_id.value())
                        return invalid();
                    const auto& stage = data.definitions->stages.begin()->second;
                    for (const auto& node : stage.nodes)
                        for (const auto& attachment : node.attachments)
                            if (const auto* candidate = std::get_if<core::Model>(&attachment)) {
                                if (model || candidate->asset != asset_id.value())
                                    return invalid();
                                model = candidate;
                            }
                }
                if (!model || std::ranges::any_of(fades->layers, [&](const auto& fade) {
                        return std::ranges::none_of(model->initial_clips, [&](const auto& clip) {
                            return fade.first == std::pair{clip.layer, clip.clip};
                        });
                    }))
                    return PreparedResult::failure(
                        {error("editor_preview.invalid_model_audition",
                               "Model audition fade has no admitted clip.")});
            }
            if (request.text_style_adapter) {
                const auto& data = decoded.value();
                const auto stage_id = core::StageId::create(request.record_id);
                const auto style_id = core::TextStyleId::create(request.record_id);
                if (!stage_id || !style_id || !data.typography ||
                    !data.typography->styles.contains(style_id.value()) ||
                    data.definitions->stages.size() != 1 ||
                    !data.definitions->stages.contains(stage_id.value()) ||
                    !data.definitions->compositions.empty() || !data.layouts.empty() ||
                    data.mounts.size() != 1 || data.mounts.front().stage != stage_id.value())
                    return PreparedResult::failure({error("editor_preview.text_style_invalid",
                                                          "Invalid focused Text Style card")});
                // The admission checks above established one matching Stage.
                const auto& stage = data.definitions->stages.begin()->second;
                if (stage.space != core::StageSpace::Canvas2D || stage.nodes.size() != 2 ||
                    stage.nodes[0].attachments.size() != 1 ||
                    !std::holds_alternative<core::Camera>(stage.nodes[0].attachments.front()) ||
                    stage.nodes[1].attachments.size() != 1 || !stage.nodes[0].children.empty() ||
                    !stage.nodes[1].children.empty())
                    return PreparedResult::failure(
                        {error("editor_preview.text_style_invalid",
                               "Text Style preview requires one camera and one text attachment")});
                const auto* text =
                    std::get_if<core::StageText>(&stage.nodes[1].attachments.front());
                if (!text || text->style != style_id.value() ||
                    !std::holds_alternative<core::InlineText>(text->content.source))
                    return PreparedResult::failure(
                        {error("editor_preview.text_style_invalid",
                               "Text Style preview does not match its selected style")});
            }
            if (request.material_adapter) {
                const auto& data = decoded.value();
                const auto stage_id = core::StageId::create(request.record_id);
                const auto* material =
                    find_material(data.shader_materials, MaterialId(request.record_id));
                const auto invalid = [] {
                    return PreparedResult::failure({error("editor_preview.material_invalid",
                                                          "Invalid focused Material swatch.")});
                };
                if (!stage_id || !material || data.definitions->stages.size() != 1 ||
                    !data.definitions->stages.contains(stage_id.value()) ||
                    !data.definitions->compositions.empty() || !data.layouts.empty() ||
                    data.controllers || data.mounts.size() != 1 ||
                    data.mounts.front().stage != stage_id.value())
                    return invalid();
                const auto& stage = data.definitions->stages.begin()->second;
                if (material->role == ShaderRole::Simulation) {
                    if (stage.space != core::StageSpace::Canvas2D || stage.nodes.size() != 2)
                        return invalid();
                    for (const auto& node : stage.nodes)
                        if (!node.children.empty() || node.composition || !node.motion.empty() ||
                            node.attachments.size() != 1)
                            return invalid();
                    const auto* camera =
                        std::get_if<core::Camera>(&stage.nodes[0].attachments.front());
                    const auto* surface = core::stage_simulation(stage.nodes[1].attachments);
                    if (!camera || !std::holds_alternative<core::Canvas2D>(camera->projection) ||
                        !surface || surface->material.material.text() != request.record_id)
                        return invalid();
                } else if (material->role == ShaderRole::ParticleProcess ||
                           material->role == ShaderRole::ParticleDraw) {
                    if (stage.space != core::StageSpace::Canvas2D || stage.nodes.size() != 2)
                        return invalid();
                    for (const auto& node : stage.nodes)
                        if (!node.children.empty() || node.composition || !node.motion.empty() ||
                            node.attachments.size() != 1)
                            return invalid();
                    const auto* camera =
                        std::get_if<core::Camera>(&stage.nodes[0].attachments.front());
                    const auto* emitter = core::stage_particle_emitter(stage.nodes[1].attachments);
                    const auto matches =
                        emitter &&
                        (material->role == ShaderRole::ParticleProcess
                             ? emitter->process_material.material.text()
                             : emitter->draw_material.material.text()) == request.record_id;
                    if (!camera || !std::holds_alternative<core::Canvas2D>(camera->projection) ||
                        !matches)
                        return invalid();
                } else {
                    if (stage.space != core::StageSpace::World3D ||
                        stage.tone_mapping != core::ToneMapping::Aces || stage.nodes.size() != 5)
                        return invalid();
                    for (const auto& node : stage.nodes)
                        if (!node.children.empty() || node.composition || !node.motion.empty() ||
                            node.attachments.size() != 1)
                            return invalid();
                    const auto* camera =
                        std::get_if<core::Camera>(&stage.nodes[0].attachments.front());
                    const auto* mesh = std::get_if<core::Mesh>(&stage.nodes[1].attachments.front());
                    if (!camera ||
                        !std::holds_alternative<core::Perspective3D>(camera->projection) || !mesh ||
                        !mesh->material || mesh->material->material.text() != request.record_id)
                        return invalid();
                    for (std::size_t i = 2; i < stage.nodes.size(); ++i) {
                        const auto* light =
                            std::get_if<core::Light>(&stage.nodes[i].attachments.front());
                        if (!light || !light->enabled || light->cast_shadows ||
                            light->kind != (i == 2 ? core::LightKind::Hemisphere
                                                   : core::LightKind::Directional))
                            return invalid();
                    }
                    if (material->role != ShaderRole::Engine3D)
                        return invalid();
                }
            }
            if (request.static_only && decoded.value().controllers)
                return PreparedResult::failure(
                    {error("editor_preview.static_controller_authority",
                           "Static rendering cannot admit live Controller resources.")});
            if (request.static_only && !decoded.value().sample_time_ms)
                return PreparedResult::failure(
                    {error("editor_preview.static_sample_required",
                           "Static Stage rendering requires an explicit sample time.")});
            if (!request.static_only && decoded.value().typography && !decoded.value().localization)
                return PreparedResult::failure(
                    {error("editor_preview.static_localization_context",
                           "Focused Typography requires a pinned locale catalog.")});
            if (request.static_only && !m_dependencies.scripts.static_initialization_active())
                return PreparedResult::failure(
                    {error("editor_preview.static_layout_not_admitted",
                           "Static Layout initialization requires an isolated script runtime.")});
            return prepare_stage_state(request, decoded.value(), mounted_layouts, std::nullopt,
                                       std::nullopt, compatible_resources);
        }
        auto decoded = core::editor::decode_editor_room_preview_document_text(request.data_json);
        if (!decoded)
            return PreparedResult::failure(std::move(decoded).error());
        if (request.static_only != bool(decoded.value().static_project))
            return PreparedResult::failure(
                {error("editor_preview.static_room_context",
                       "Static and interactive Room authority cannot be interchanged.")});
        if (!request.static_only) {
            auto closure = validate_room_manifest_closure(request, decoded.value());
            if (!closure)
                return PreparedResult::failure(std::move(closure).error());
        }
        room_document = std::make_unique<core::editor::TypedEditorRoomPreviewDocument>(
            std::move(decoded).value());
        return prepare_room_state(request, *room_document, mounted_layouts);
    }();
    if (!prepared) {
        auto diagnostics = std::move(prepared).error();
        m_dependencies.report(diagnostics);
        m_dependencies.complete(request, "failed", diagnostics);
        return false;
    }
    auto prepared_state_holder = std::move(*prepared.value_if());
    auto& prepared_state = *prepared_state_holder;
    const auto source_generation = m_dependencies.assets.source_generation_on_owner();
    auto requests = build_asset_requests(request, *prepared_state.materials, source_generation,
                                         &prepared_state);
    if (!requests) {
        auto diagnostics = std::move(requests).error();
        release_state(prepared_state);
        m_dependencies.report(diagnostics);
        m_dependencies.complete(request, "failed", diagnostics);
        return false;
    }
    std::set<assets::AssetCacheKey> keys;
    for (const auto& descriptor : *requests.value_if())
        keys.insert(descriptor.cache_key);
    prepared_state.leased_asset_keys = keys;
    prepared_state.stage_resource_signature =
        request.room_adapter ? std::string{}
                             : core::editor::focused_stage_resource_signature(request.data_json);
    prepared_state.manifest_resources = request.resources;
    prepared_state.manifest_resource_revision = request.resource_revision;
    prepared_state.adapter_flags = {request.model_adapter, request.character_adapter,
                                    request.text_style_adapter, request.material_adapter,
                                    request.dialogue_speech_adapter};
    if (prepared_state.snapshot && prepared_state.snapshot->stages)
        prepared_state.controller_attachments =
            focused_controller_attachments(*prepared_state.snapshot->stages);
#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (!request.room_adapter && !request.static_only &&
        request.kind == core::editor::FocusedEditorDocumentKind::Stage &&
        !std::ranges::any_of(prepared_state.adapter_flags, [](bool flag) { return flag; }))
        prepared_state.committed_stage_data_json = request.data_json;
#endif

    prepared_state.leased_source_generation = source_generation.value;
    if (compatible_resources && prepared_state.snapshot && m_committed.snapshot->stages &&
        prepared_state.snapshot->stages &&
        same_layout_mounts(*m_committed.snapshot->stages, *prepared_state.snapshot->stages) &&
        std::ranges::equal(
            m_committed.snapshot->stages->stages, prepared_state.snapshot->stages->stages,
            [](const core::MountedStage& old_stage, const core::MountedStage& new_stage) {
                return old_stage.key == new_stage.key && old_stage.stage == new_stage.stage &&
                       old_stage.space == new_stage.space;
            }) &&
        prepared_state.controller_attachments == m_committed.controller_attachments &&
        m_committed.leased_source_generation == source_generation.value &&
        std::ranges::includes(m_committed.leased_asset_keys, keys)) {
        const auto* frame = m_dependencies.stage.frame();
        if (!frame) {
            release_state(prepared_state);
            return reject({error("editor_preview.focused_frame_missing",
                                 "Focused Stage has no committed frame.")});
        }
        auto publication = *prepared_state.snapshot;
        if (m_controller_host && m_controller_mode != core::editor::FocusedControllerMode::Neutral)
            publication.stages = m_controller_host->compose_transients(publication.stages);
        auto reconciled = m_dependencies.stage.reconcile_focused_in_place(
            publication, frame->viewport, m_dependencies.admit_live_stage);
        if (reconciled) {
            auto occurrences = std::move(prepared_state.occurrences);
            auto snapshot = std::move(prepared_state.snapshot);
            auto owner = std::move(prepared_state.owner);
            // The resource signature already matches the authored sampleTimeMs.
            // Retain any independent playhead seek made since publication.
            m_committed.occurrences = std::move(occurrences);
            m_committed.snapshot = std::move(snapshot);
            m_committed.owner = std::move(owner);
            if (const auto generation =
                    runtime::CapabilityGeneration::from_number(request.apply_sequence)) {
                if (m_committed.query_provider)
                    static_cast<FocusedRoomQueryProvider*>(m_committed.query_provider.get())
                        ->set_generation(*generation);
                if (m_controller_queries)
                    static_cast<FocusedRoomQueryProvider*>(m_controller_queries.get())
                        ->set_generation(*generation);
            }
            m_committed.sample_generation = request.apply_sequence;
            m_committed.sample_request_seq = 0;
            m_committed.controller_request_seq = 0;
#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
            m_committed.committed_stage_data_json =
                std::move(prepared_state.committed_stage_data_json);
            m_committed.has_transient_patch = false;
            m_committed.transient_snapshot.reset();
            m_committed.transient_request_seq = 0;
#endif
            if (m_dependencies.world_presentation_changed)
                m_dependencies.world_presentation_changed();
            notify_controller_state();
            release_state(prepared_state);
            m_dependencies.complete(request, "applied", {});
            return true;
        }
        // A Layout image can still be queued for this GPU frame. A full replacement always works.
        if (mounted_layouts.empty()) {
            auto diagnostics = std::move(reconciled).error();
            release_state(prepared_state);
            return reject(std::move(diagnostics));
        }
    }
    if (compatible_resources) {
        reset_controller_preview();
        const auto generation = runtime::CapabilityGeneration::from_number(request.apply_sequence);
        if (!generation) {
            release_state(prepared_state);
            return reject(
                {error("editor_preview.focused_generation_invalid", "Invalid Stage generation.")});
        }
        auto environment = m_dependencies.scripts.create_environment(data_asset_bindings(request));
        if (!environment) {
            release_state(prepared_state);
            return reject(script_error(environment.error()));
        }
        prepared_state.script_environment = environment.value();
        prepared_state.query_provider = std::make_shared<FocusedRoomQueryProvider>(
            core::editor::TypedFocusedRoomLuaAdmission{},
            core::editor::TypedFocusedRoomQueryState{}, *generation);
        prepared_state.cursor_commands = std::make_shared<FocusedCursorCommandProvider>(
            prepared_state.query_provider, m_dependencies.set_cursor,
            m_dependencies.set_cursor_image, m_dependencies.clear_cursor);
    }
    m_dependencies.bind_candidate_materials(&*prepared_state.materials);
    auto group = std::make_unique<assets::MandatoryAssetRequestGroup>(
        m_dependencies.assets, std::move(*requests.value_if()),
        assets::MandatoryAssetGroupOptions{.show_overlay_immediately = false,
                                           .presentation_revision = std::nullopt});
    m_dependencies.bind_candidate_materials(nullptr);
    auto candidate = std::make_unique<Candidate>();
    candidate->request = std::move(request);
    candidate->room_document = std::move(room_document);
    candidate->state = std::move(prepared_state);
    candidate->mounted_layouts = std::move(mounted_layouts);
    candidate->source_generation = source_generation;
    candidate->asset_group = std::move(group);
    m_candidate = std::move(candidate);
    return true;
}

void FocusedPreviewPresenter::fail_candidate(core::Diagnostics diagnostics)
{
    if (!m_candidate)
        return;
    m_dependencies.complete(m_candidate->request, "failed", diagnostics);
    release_state(m_candidate->state);
    m_candidate.reset();
}

void FocusedPreviewPresenter::fail_non_room_candidate(core::Diagnostics diagnostics)
{
    if (!m_non_room_candidate)
        return;
    m_dependencies.complete(m_non_room_candidate->request, "failed", diagnostics);
    m_non_room_candidate.reset();
}

void FocusedPreviewPresenter::commit_non_room_candidate(assets::StructuredAssetLeaseSet leases)
{
    if (!m_non_room_candidate)
        return;
    auto candidate_holder = std::move(m_non_room_candidate);
    auto& candidate = *candidate_holder;
    if (candidate.request.project_instance_id != m_project_instance_id ||
        candidate.request.apply_sequence != m_latest_apply_sequence) {
        candidate.asset_group->cancel_on_owner();
        m_dependencies.complete(candidate.request, "superseded", {});
        return;
    }
    auto transaction = m_publication_scope.begin_transaction_on_owner(std::move(leases),
                                                                      candidate.source_generation);
    auto prepared_state_holder = std::make_unique<FocusedState>();
    auto& prepared_state = *prepared_state_holder;
    prepared_state.owner = {.kind = owner_kind(candidate.request.kind),
                            .project_instance_id = candidate.request.project_instance_id,
                            .record_id = candidate.request.record_id,
                            .revision = candidate.request.revision,
                            .apply_sequence = candidate.request.apply_sequence};
    prepared_state.materials = candidate.materials;
    prepared_state.static_only = candidate.request.static_only;

    const auto fail = [&](core::Diagnostics diagnostics) {
        m_dependencies.layouts.rollback_focused_preview();
        release_state(prepared_state);
        m_dependencies.report(diagnostics);
        m_dependencies.complete(candidate.request, "failed", diagnostics);
    };

    std::function<void()> environment_commit;
    core::Diagnostics preparation_diagnostics;
    bool prepared = std::visit(
        [&](const auto& document) {
            using T = std::decay_t<decltype(document)>;
            if constexpr (std::is_same_v<T, core::editor::TypedEditorLayoutPreviewDocument>) {
                if (!m_dependencies.prepare_layout_environment) {
                    preparation_diagnostics = {
                        error("editor_preview.layout_environment_unavailable",
                              "Focused Layout environment preparation is not configured")};
                    return false;
                }
                if (!m_dependencies.standalone_layout_style_prefix) {
                    preparation_diagnostics = {
                        error("editor_preview.layout_style_defaults_unavailable",
                              "Focused Layout preview style defaults are not configured")};
                    return false;
                }
                auto environment = m_dependencies.prepare_layout_environment(document.environment);
                if (!environment) {
                    preparation_diagnostics = std::move(environment).error();
                    return false;
                }
                environment_commit = std::move(*environment.value_if());
                if (!environment_commit) {
                    preparation_diagnostics = {
                        error("editor_preview.layout_environment_commit_missing",
                              "Focused Layout environment preparation returned no commit")};
                    return false;
                }

                const auto generation =
                    runtime::CapabilityGeneration::from_number(candidate.request.apply_sequence);
                if (!generation) {
                    preparation_diagnostics = {
                        error("editor_preview.focused_layout_generation_invalid",
                              "Focused Layout apply sequence must be nonzero")};
                    return false;
                }
                auto script_environment = m_dependencies.scripts.create_environment(
                    data_asset_bindings(candidate.request));
                if (!script_environment) {
                    preparation_diagnostics = script_error(script_environment.error());
                    return false;
                }
                prepared_state.script_environment = *script_environment.value_if();
                prepared_state.query_provider = std::make_shared<FocusedRoomQueryProvider>(
                    core::editor::TypedFocusedRoomLuaAdmission{},
                    core::editor::TypedFocusedRoomQueryState{}, *generation);
                prepared_state.cursor_commands = std::make_shared<FocusedCursorCommandProvider>(
                    prepared_state.query_provider, m_dependencies.set_cursor,
                    m_dependencies.set_cursor_image, m_dependencies.clear_cursor);
                runtime::RuntimeCapabilityIssuer issuer(
                    *prepared_state.query_provider, *prepared_state.cursor_commands, *generation);
                const auto capabilities =
                    issuer.issue(candidate.request.static_only
                                     ? runtime::RuntimeCapabilityProfile::StaticLayoutInitialization
                                     : runtime::RuntimeCapabilityProfile::GameplayLayoutEvent);
                if (!capabilities) {
                    preparation_diagnostics = {
                        error("editor_preview.focused_layout_capabilities_failed",
                              "Focused Layout capabilities could not be issued")};
                    return false;
                }
                m_dependencies.bind_candidate_materials(&candidate.materials);
                auto prefix = m_dependencies.standalone_layout_style_prefix(
                    document.layout_kind == core::editor::EditorPreviewLayoutKind::Fragment);
                if (candidate.request.static_only)
                    prefix = static_layout_default_style(m_dependencies.assets, std::move(prefix));
                auto staged = m_dependencies.layouts.stage_focused_preview(
                    {standalone_layout_definition(document, std::move(prefix))},
                    m_dependencies.scripts, prepared_state.script_environment, *capabilities);
                m_dependencies.bind_candidate_materials(nullptr);
                if (!staged) {
                    preparation_diagnostics = std::move(staged).error();
                    return false;
                }
                return true;
            } else {
                if (!m_dependencies.active_shader_variant) {
                    preparation_diagnostics = {
                        error("preview.shader.variant_unavailable",
                              "The active renderer Shader variant is not available.")};
                    return false;
                }
                if (shader_variant_name(document.active_shader_variant) !=
                    m_dependencies.active_shader_variant()) {
                    preparation_diagnostics = {
                        error("preview.shader.variant_mismatch",
                              "Focused Shader document variant does not match the active renderer.",
                              "/activeShaderVariant")};
                    return false;
                }
                if (!m_dependencies.prepare_clear_environment) {
                    preparation_diagnostics = {
                        error("editor_preview.shader_environment_unavailable",
                              "Focused Shader environment preparation is not configured")};
                    return false;
                }
                auto environment = m_dependencies.prepare_clear_environment();
                if (!environment) {
                    preparation_diagnostics = std::move(environment).error();
                    return false;
                }
                environment_commit = std::move(*environment.value_if());
                if (!environment_commit) {
                    preparation_diagnostics = {
                        error("editor_preview.shader_environment_commit_missing",
                              "Focused Shader environment preparation returned no commit")};
                    return false;
                }
                m_dependencies.bind_candidate_materials(&candidate.materials);
                auto staged = m_dependencies.layouts.stage_focused_preview(
                    {shader_layout_definition(document)});
                m_dependencies.bind_candidate_materials(nullptr);
                if (!staged) {
                    preparation_diagnostics = std::move(staged).error();
                    return false;
                }
                return true;
            }
        },
        candidate.document);
    if (!prepared) {
        fail(std::move(preparation_diagnostics));
        return;
    }
    if (candidate.request.static_only &&
        !m_dependencies.scripts.static_initialization_failure().empty()) {
        fail({error("editor_preview.static_layout_initialization",
                    std::string(m_dependencies.scripts.static_initialization_failure()))});
        return;
    }

    auto committed = transaction.commit_on_owner(false);
    if (!committed) {
        fail({std::move(committed).error()});
        return;
    }

    environment_commit();
    m_dependencies.apply_materials(candidate.materials);
    if (m_dependencies.configure_cursor_resources)
        m_dependencies.configure_cursor_resources(candidate.request.resources);
    m_dependencies.bind_input_sink(&m_passive_input);
    if (m_dependencies.retire_legacy_preview)
        m_dependencies.retire_legacy_preview();
    release_state(m_rollback);
    m_rollback = std::move(m_committed);
    m_committed = std::move(prepared_state);
    if (candidate.request.static_only) {
        const auto generation =
            runtime::CapabilityGeneration::from_number(candidate.request.apply_sequence);
        runtime::RuntimeCapabilityIssuer issuer(*m_committed.query_provider,
                                                *m_committed.cursor_commands, *generation);
        const auto capabilities =
            issuer.issue(runtime::RuntimeCapabilityProfile::StaticLayoutInitialization);
        if (!capabilities) {
            m_dependencies.complete(candidate.request, "failed",
                                    {error("editor_preview.focused_layout_capabilities_failed",
                                           "Static Layout capabilities could not be issued")});
            return;
        }
        auto activation =
            m_dependencies.scripts.activate_environment(m_committed.script_environment);
        m_dependencies.scripts.replace_runtime_capabilities(*capabilities);
        m_dependencies.layouts.commit_focused_preview();
        m_dependencies.scripts.clear_runtime_capabilities();
        m_dependencies.scripts.seal_static_initialization();
    } else {
        m_dependencies.layouts.commit_focused_preview();
    }
    m_dependencies.stage.reset();
    if (m_dependencies.world_presentation_changed)
        m_dependencies.world_presentation_changed();
    m_dependencies.world_resources.clear();
    if (candidate.request.static_only &&
        !m_dependencies.scripts.static_initialization_failure().empty())
        m_dependencies.complete(
            candidate.request, "failed",
            {error("editor_preview.static_layout_initialization",
                   std::string(m_dependencies.scripts.static_initialization_failure()))});
    else
        m_dependencies.complete(candidate.request, "applied", {});
}

void FocusedPreviewPresenter::commit_candidate(assets::StructuredAssetLeaseSet leases)
{
    if (!m_candidate)
        return;
    auto candidate_holder = std::move(m_candidate);
    auto& candidate = *candidate_holder;
    if (candidate.request.project_instance_id != m_project_instance_id ||
        candidate.request.apply_sequence != m_latest_apply_sequence) {
        candidate.asset_group->cancel_on_owner();
        m_dependencies.complete(candidate.request, "superseded", {});
        release_state(candidate.state);
        return;
    }
    auto transaction = m_publication_scope.begin_transaction_on_owner(std::move(leases),
                                                                      candidate.source_generation);
    const auto generation =
        runtime::CapabilityGeneration::from_number(candidate.request.apply_sequence);
    if (!generation) {
        m_dependencies.complete(candidate.request, "failed",
                                {error("editor_preview.focused_layout_capabilities_failed",
                                       "Focused Layout capabilities could not be issued")});
        release_state(candidate.state);
        return;
    }
    if (!candidate.state.cursor_commands) {
        m_dependencies.complete(candidate.request, "failed",
                                {error("editor_preview.focused_layout_cursor_commands_missing",
                                       "Focused Layout cursor commands are unavailable")});
        release_state(candidate.state);
        return;
    }
    auto layout_issuer =
        candidate.state.static_room_gateway
            ? runtime::RuntimeCapabilityIssuer(*candidate.state.static_room_gateway, *generation)
            : runtime::RuntimeCapabilityIssuer(*candidate.state.query_provider,
                                               *candidate.state.cursor_commands, *generation);
    const auto layout_capabilities =
        layout_issuer.issue(candidate.request.static_only
                                ? runtime::RuntimeCapabilityProfile::StaticLayoutInitialization
                                : runtime::RuntimeCapabilityProfile::GameplayLayoutEvent);
    if (!layout_capabilities) {
        m_dependencies.complete(candidate.request, "failed",
                                {error("editor_preview.focused_layout_capabilities_failed",
                                       "Focused Layout capabilities could not be issued")});
        release_state(candidate.state);
        return;
    }
    std::unordered_map<std::string, core::PresentationLayoutRoomGeometry> room_layout_geometries;
    if (candidate.room_document && candidate.room_document->static_project) {
        const auto room = decoded_id<core::RoomId>(candidate.room_document->room_id);
        const auto* definition = candidate.room_document->static_project->find_room(room);
        const auto& space = definition->presentation_space;
        const core::PresentationCamera camera{space, space.default_view};
        for (const auto& placement : definition->placements)
            if (placement.presentation.layout)
                room_layout_geometries.insert_or_assign(
                    placement.id.text(),
                    core::PresentationLayoutRoomGeometry{placement.bounds, camera});
    } else if (candidate.room_document) {
        const auto& space = candidate.room_document->world.presentation_space;
        const core::PresentationCamera camera{{.size = space.size,
                                               .bounds = space.bounds,
                                               .edge_policy = space.edge_policy,
                                               .default_view = space.view,
                                               .views = {}},
                                              space.view};
        for (const auto& placement : candidate.room_document->world.placements) {
            if (!placement.layout_id)
                continue;
            room_layout_geometries.insert_or_assign(
                placement.id, core::PresentationLayoutRoomGeometry{
                                  {placement.bounds.x, placement.bounds.y, placement.bounds.width,
                                   placement.bounds.height},
                                  camera});
        }
    }
    m_dependencies.bind_candidate_materials(&*candidate.state.materials);
    auto layout_result = candidate.room_document
                             ? m_dependencies.layouts.stage_focused_preview(
                                   candidate.mounted_layouts, m_dependencies.scripts,
                                   candidate.state.script_environment, *layout_capabilities,
                                   decoded_id<core::RoomId>(candidate.room_document->room_id),
                                   room_layout_geometries)
                             : m_dependencies.layouts.stage_focused_preview(
                                   candidate.mounted_layouts, m_dependencies.scripts,
                                   candidate.state.script_environment, *layout_capabilities);
    m_dependencies.bind_candidate_materials(nullptr);
    if (!layout_result) {
        m_dependencies.complete(candidate.request, "failed", std::move(layout_result).error());
        release_state(candidate.state);
        return;
    }
    if (candidate.request.static_only &&
        !m_dependencies.scripts.static_initialization_failure().empty()) {
        m_dependencies.layouts.rollback_focused_preview();
        m_dependencies.complete(
            candidate.request, "failed",
            {error("editor_preview.static_layout_initialization",
                   std::string(m_dependencies.scripts.static_initialization_failure()))});
        release_state(candidate.state);
        return;
    }
    candidate.prepared_world_resources = std::make_unique<AssetWorldPresentationResourceResolver>(
        m_dependencies.assets, assets::AssetLeaseLookupScope::FocusedPreview);
    candidate.prepared_world_resources->set_stage_text_shaper(
        m_dependencies.world_resources.stage_text_shaper());
    candidate.prepared_world_resources->bind_catalog(candidate.state.world_catalog);
    candidate.prepared_world_resources->set_fixed_preview_sample_time(
        candidate.state.authored_sample_time_ms);
    if (!candidate.state.snapshot) {
        m_dependencies.layouts.rollback_focused_preview();
        m_dependencies.complete(candidate.request, "failed",
                                {error("editor_preview.room_snapshot_missing",
                                       "Focused Room candidate has no prepared snapshot.")});
        release_state(candidate.state);
        return;
    }
    m_dependencies.bind_candidate_materials(&*candidate.state.materials);
    // The environment commits only after the Stage is ready, but its raster size already decides
    // the Stage's surface extents.
    if (m_dependencies.bind_candidate_environment)
        m_dependencies.bind_candidate_environment(&*candidate.state.environment);
    // Preparing with authored framing and restoring the workspace after publication would show the
    // authored framing for a frame, because a queued LayoutSurface defers that restore.
    const auto workspace_viewport =
        m_dependencies.workspace_viewport
            ? m_dependencies.workspace_viewport(candidate.request, *candidate.state.environment)
            : std::nullopt;
    // An edit that needs new resources must not restart the preview the user is watching.
    const auto plain_stage = [](const FocusedState& state) {
        return state.owner.kind == FocusedContentKind::Stage && !state.owner.room_adapter &&
               !state.static_only && !state.model_preview_fades && !state.character_audition &&
               std::ranges::none_of(state.adapter_flags, [](bool flag) { return flag; });
    };
    const bool same_preview =
        plain_stage(m_committed) && plain_stage(candidate.state) &&
        m_committed.owner.project_instance_id == candidate.state.owner.project_instance_id &&
        m_committed.owner.record_id == candidate.state.owner.record_id &&
        m_committed.owner.composition_adapter == candidate.state.owner.composition_adapter &&
        m_committed.authored_sample_time_ms == candidate.state.authored_sample_time_ms;
    const bool continue_playback = same_preview && m_committed.leased_source_generation ==
                                                       candidate.state.leased_source_generation;
    if (continue_playback)
        candidate.state.sample_time_ms = m_committed.sample_time_ms;
    // Changed sources need new video decoders, and those are only ready at the authored time.
    // Seek after publication instead of preparing at the playhead.
    else if (same_preview && !candidate.state.world_catalog.text_style_playback)
        candidate.resume_sample_time_ms = m_committed.sample_time_ms;
    auto world_result = m_dependencies.stage.prepare_replacement(
        *candidate.prepared_world_resources, *candidate.state.snapshot,
        workspace_viewport.value_or(
            Size{static_cast<float>(candidate.state.environment->reference_resolution.width),
                 static_cast<float>(candidate.state.environment->reference_resolution.height)}),
        {}, candidate.state.sample_time_ms, candidate.state.model_preview_fades,
        candidate.state.character_audition,
        candidate.state.spring_bone_preview == core::editor::FocusedSpringBonePreview::Live,
        workspace_viewport.has_value(), continue_playback);
    if (world_result && candidate.state.dialogue_speech &&
        !world_result.value()->set_focused_text_graphemes(0))
        world_result = decltype(world_result)::failure({error(
            "editor_preview.dialogue_speech_invalid", "Focused Dialogue text is unavailable.")});
    if (m_dependencies.bind_candidate_environment)
        m_dependencies.bind_candidate_environment(nullptr);
    if (world_result && m_dependencies.admit_stage) {
        auto admitted = m_dependencies.admit_stage(*world_result.value(), candidate.request);
        if (!admitted)
            world_result = decltype(world_result)::failure(std::move(admitted).error());
    }
    m_dependencies.bind_candidate_materials(nullptr);
    if (!world_result) {
        m_dependencies.layouts.rollback_focused_preview();
        m_dependencies.complete(candidate.request, "failed", std::move(world_result).error());
        release_state(candidate.state);
        return;
    }
    candidate.prepared_stage = std::move(world_result).value();
    candidate.transaction = std::move(transaction);
    candidate.workspace_viewport = workspace_viewport.has_value();
    // Admission has drawn each LayoutSurface before its document's show handler ran, and that image
    // is reused for the rest of this GPU frame. Publish on the next update so that the first
    // visible image is drawn after the handler.
    if (!candidate.request.static_only &&
        !candidate.prepared_stage->frame()->layout_surfaces.empty()) {
        m_candidate = std::move(candidate_holder);
        return;
    }
    publish_candidate(std::move(candidate_holder), &*layout_capabilities);
}

void FocusedPreviewPresenter::publish_candidate(
    std::unique_ptr<Candidate> candidate_holder,
    const runtime::RuntimeCapabilitySet* static_capabilities)
{
    auto& candidate = *candidate_holder;
    auto prepared_environment = m_dependencies.prepare_environment(*candidate.state.environment,
                                                                   candidate.workspace_viewport);
    if (!prepared_environment) {
        m_dependencies.layouts.rollback_focused_preview();
        m_dependencies.complete(candidate.request, "failed",
                                std::move(prepared_environment).error());
        release_state(candidate.state);
        return;
    }
    auto prepared_ui = m_dependencies.prepare_ui_values(RuntimeUiGameplayValues{
        candidate.request.apply_sequence, candidate.state.static_gameplay_values});
    if (!prepared_ui) {
        m_dependencies.layouts.rollback_focused_preview();
        m_dependencies.complete(candidate.request, "failed", std::move(prepared_ui).error());
        release_state(candidate.state);
        return;
    }
    auto environment_commit = std::move(*prepared_environment.value_if());
    auto ui_commit = std::move(*prepared_ui.value_if());
    // Keep the complete previous resource set alongside the retained Stage
    // frame. A later successful publication replaces that predecessor.
    auto committed = candidate.transaction->commit_on_owner(true);
    if (!committed) {
        m_dependencies.layouts.rollback_focused_preview();
        auto diagnostics = core::Diagnostics{std::move(committed).error()};
        m_dependencies.report(diagnostics);
        m_dependencies.complete(candidate.request, "failed", diagnostics);
        release_state(candidate.state);
        return;
    }
    environment_commit();
    if (candidate.state.materials)
        m_dependencies.apply_materials(*candidate.state.materials);
    if (m_dependencies.configure_cursors)
        m_dependencies.configure_cursors(candidate.state.cursors);
    if (m_dependencies.configure_cursor_resources)
        m_dependencies.configure_cursor_resources(candidate.request.resources);
    m_dependencies.commit_ui_values(std::move(ui_commit));
    m_dependencies.bind_input_sink(&m_passive_input);
    if (m_dependencies.retire_legacy_preview)
        m_dependencies.retire_legacy_preview();
    if (candidate.request.static_only) {
        // The initial show is part of the same admitted environment and
        // instruction budget as dedicated Lua and RML load events.
        auto activation =
            m_dependencies.scripts.activate_environment(candidate.state.script_environment);
        m_dependencies.scripts.replace_runtime_capabilities(*static_capabilities);
        m_dependencies.layouts.commit_focused_preview();
        m_dependencies.scripts.clear_runtime_capabilities();
        m_dependencies.scripts.seal_static_initialization();
    } else {
        m_dependencies.layouts.commit_focused_preview();
    }
    m_dependencies.world_resources.set_asset_lease_lookup_scope(
        assets::AssetLeaseLookupScope::FocusedPreview);
    m_dependencies.world_resources.bind_catalog(candidate.state.world_catalog);
    m_dependencies.world_resources.set_fixed_preview_sample_time(
        candidate.state.authored_sample_time_ms);
    m_dependencies.stage.adopt_replacement(*candidate.prepared_stage);
    if (m_dependencies.world_presentation_changed)
        m_dependencies.world_presentation_changed();
    candidate.state.passive_input_baseline = m_passive_input.baseline;
    release_state(m_rollback);
    m_rollback = std::move(m_committed);
    candidate.state.sample_generation = candidate.request.apply_sequence;
    m_committed = std::move(candidate.state);
    if (candidate.resume_sample_time_ms &&
        candidate.resume_sample_time_ms != m_committed.sample_time_ms &&
        m_dependencies.stage.set_focused_preview_sample_time(candidate.resume_sample_time_ms))
        m_committed.sample_time_ms = candidate.resume_sample_time_ms;
    if (candidate.request.static_only &&
        !m_dependencies.scripts.static_initialization_failure().empty()) {
        m_dependencies.complete(
            candidate.request, "failed",
            {error("editor_preview.static_layout_initialization",
                   std::string(m_dependencies.scripts.static_initialization_failure()))});
    } else {
        m_dependencies.complete(candidate.request, "applied", {});
    }
}

void FocusedPreviewPresenter::update()
{
    if (m_non_room_candidate) {
        m_non_room_candidate->asset_group->poll_on_owner();
        switch (m_non_room_candidate->asset_group->state_on_owner()) {
        case assets::MandatoryAssetGroupState::Pending:
            break;
        case assets::MandatoryAssetGroupState::Failed:
        case assets::MandatoryAssetGroupState::Canceled:
            fail_non_room_candidate(
                {error("editor_preview.non_room_candidate_failed",
                       "Focused Layout or Shader candidate asset preparation failed.")});
            break;
        case assets::MandatoryAssetGroupState::Ready: {
            auto leases = m_non_room_candidate->asset_group->take_ready_leases_on_owner();
            if (!leases) {
                fail_non_room_candidate(
                    {error("editor_preview.non_room_candidate_leases_missing",
                           "Focused candidate completed without typed leases.")});
            } else {
                commit_non_room_candidate(std::move(*leases));
            }
            break;
        }
        }
    }
    if (!m_candidate)
        return;
    if (m_candidate->transaction) {
        publish_candidate(std::move(m_candidate), nullptr);
        return;
    }
    m_candidate->asset_group->poll_on_owner();
    switch (m_candidate->asset_group->state_on_owner()) {
    case assets::MandatoryAssetGroupState::Pending:
        return;
    case assets::MandatoryAssetGroupState::Failed:
    case assets::MandatoryAssetGroupState::Canceled:
        fail_candidate(m_candidate->asset_group->progress_on_owner().diagnostics);
        return;
    case assets::MandatoryAssetGroupState::Ready:
        break;
    }
    auto leases = m_candidate->asset_group->take_ready_leases_on_owner();
    if (!leases) {
        fail_candidate({error("editor_preview.room_candidate_leases_missing",
                              "Focused Room candidate completed without typed leases.")});
        return;
    }
    commit_candidate(std::move(*leases));
}

} // namespace noveltea::host
