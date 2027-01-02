#include "host/layout_realizer.hpp"

#include "noveltea/core/layout_policies.hpp"
#include "noveltea/render/stage_surface_pass.hpp"
#include "ui/rmlui/runtime_ui.hpp"

#include <algorithm>
#include <bitset>
#include <cassert>
#include <cctype>
#include <cmath>
#include <limits>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <utility>

namespace noveltea::host {

using presentation::RuntimeLayoutBuiltinDocument;
using presentation::RuntimeMountedLayout;

namespace {

class RuntimeUiLayoutBackend final : public LayoutRealizer::Backend {
public:
    explicit RuntimeUiLayoutBackend(RuntimeUI& runtime_ui) noexcept : m_runtime_ui(runtime_ui) {}

    bool document_exists(const std::string& document_id) const override
    {
        return m_runtime_ui.has_document(document_id);
    }

    bool load_builtin(const std::string& document_id, RuntimeLayoutBuiltinDocument document,
                      const core::MountedLayoutPolicy& policy,
                      LayoutCompositionGroup composition_group, core::MountedLayoutOwner owner,
                      core::LayoutScalePolicy scale_policy,
                      LayoutContextCompatibilityGroup compatibility_group,
                      core::LayoutSurfaceSize surface_size) override
    {
        return m_runtime_ui.load_builtin_for_layout(document, false, policy, composition_group,
                                                    owner, scale_policy, compatibility_group,
                                                    document_id, surface_size);
    }

    bool load_path(const std::string& document_id, const std::string& logical_path,
                   const core::MountedLayoutPolicy& policy,
                   LayoutCompositionGroup composition_group, core::MountedLayoutOwner owner,
                   core::LayoutScalePolicy scale_policy,
                   LayoutContextCompatibilityGroup compatibility_group,
                   core::LayoutSurfaceSize surface_size) override
    {
        return m_runtime_ui.load_document_for_layout(document_id, logical_path, false, policy,
                                                     composition_group, owner, scale_policy,
                                                     compatibility_group, surface_size);
    }

    bool load_memory(const std::string& document_id, const std::string& rml,
                     const std::string& source_url, const core::MountedLayoutPolicy& policy,
                     LayoutCompositionGroup composition_group, core::MountedLayoutOwner owner,
                     core::LayoutScalePolicy scale_policy,
                     LayoutContextCompatibilityGroup compatibility_group,
                     core::LayoutSurfaceSize surface_size) override
    {
        return m_runtime_ui.load_document_from_memory_for_layout(
            document_id, rml, source_url, false, policy, composition_group, owner, scale_policy,
            compatibility_group, surface_size);
    }

    bool apply_policy(const std::string& document_id, const core::MountedLayoutPolicy& policy,
                      LayoutCompositionGroup composition_group, core::MountedLayoutOwner owner,
                      core::LayoutScalePolicy scale_policy,
                      LayoutContextCompatibilityGroup compatibility_group,
                      core::LayoutSurfaceSize surface_size) override
    {
        return m_runtime_ui.apply_layout_policy(document_id, policy, composition_group, owner,
                                                scale_policy, compatibility_group, surface_size);
    }

    bool set_visible(const std::string& document_id, bool visible) override
    {
        return visible ? m_runtime_ui.show_document(document_id)
                       : m_runtime_ui.hide_document(document_id);
    }

    void set_modal_suppression(const std::string& document_id,
                               presentation::LayoutModalSuppression suppression) override
    {
        m_runtime_ui.set_document_modal_suppression(document_id, suppression);
    }

    bool set_opacity(const std::string& document_id, float opacity) override
    {
        return m_runtime_ui.set_document_opacity(document_id, opacity);
    }

    bool set_mount_context(const std::string& document_id, const RuntimeMountedLayout& layout,
                           bool staged) override
    {
        if (layout.semantic_owner && layout.semantic_key && layout.occurrence) {
            m_runtime_ui.set_layout_mount_context(
                document_id,
                RuntimeUiLayoutMountContext{
                    *layout.semantic_owner, *layout.semantic_key, *layout.occurrence, layout.inputs,
                    layout.connected_signals, layout.state_shape, layout.state_values,
                    layout.material_parameters, layout.material_camera_zoom, layout.trigger_context,
                    layout.material_textures, layout.mounted.layout.text(),
                    layout.mounted.policy.local_order, layout.room_geometry, layout.hud_values,
                    layout.hud_connected, layout.activity_bounds, layout.declared_feed_ports,
                    layout.allow_camera_feeds},
                staged);
        } else {
            m_runtime_ui.set_layout_mount_context(document_id, std::nullopt, staged);
        }
        return true;
    }

    void clear_mount_context(const std::string& document_id) override
    {
        m_runtime_ui.set_layout_mount_context(document_id, std::nullopt);
    }

    bool with_layout_invocation(const std::string& document_id,
                                const std::function<bool()>& dispatch) override
    {
        return m_runtime_ui.with_layout_invocation(document_id, dispatch);
    }

    void set_cursor_image_dependencies(const std::string& document_id,
                                       std::vector<std::string> logical_paths) override
    {
        m_runtime_ui.set_layout_cursor_image_dependencies(document_id, std::move(logical_paths));
    }

    bool apply_order(const std::vector<std::string>& ordered_document_ids) override
    {
        return m_runtime_ui.apply_layout_order(ordered_document_ids);
    }

    core::Result<void, core::Diagnostics>
    prepare_publication(const std::vector<std::string>& ordered_document_ids,
                        const std::vector<std::string>& retired_document_ids) override
    {
        using Result = core::Result<void, core::Diagnostics>;
        if (!m_runtime_ui.can_publish_layouts(ordered_document_ids, retired_document_ids))
            return Result::failure(
                {{.code = "layout_realizer.document_unavailable",
                  .message = "Layout publication requires live document contexts"}});
        return Result::success();
    }

    bool unload(const std::string& document_id) override
    {
        return !document_exists(document_id) || m_runtime_ui.unload_document(document_id);
    }

    void set_system_layout_documents(
        const std::vector<presentation::RuntimeSystemLayoutDocumentBinding>& bindings) override
    {
        m_runtime_ui.set_system_layout_documents(bindings);
    }

private:
    RuntimeUI& m_runtime_ui;
};

const char* owner_name(core::MountedLayoutOwner owner) noexcept
{
    switch (owner) {
    case core::MountedLayoutOwner::Gameplay:
        return "gameplay";
    case core::MountedLayoutOwner::Shell:
        return "shell";
    }
    return "unknown";
}

const char* plane_name(core::PresentationPlane plane) noexcept
{
    switch (plane) {
    case core::PresentationPlane::WorldBackground:
        return "world-background";
    case core::PresentationPlane::WorldContent:
        return "world-content";
    case core::PresentationPlane::WorldOverlay:
        return "world-overlay";
    case core::PresentationPlane::GameUi:
        return "game-ui";
    case core::PresentationPlane::MenuOverlay:
        return "menu-overlay";
    case core::PresentationPlane::Modal:
        return "modal";
    case core::PresentationPlane::Transition:
        return "transition";
    case core::PresentationPlane::Debug:
        return "debug";
    }
    return "unknown";
}

std::string source_name(const LayoutRealizationSource& source)
{
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, ProjectLayoutRealizationSource>) {
                return "project-resource";
            } else if constexpr (std::is_same_v<T, BuiltinLayoutRealizationSource>) {
                return "builtin:" + std::to_string(static_cast<unsigned>(value.document));
            } else if constexpr (std::is_same_v<T, AssetLayoutRealizationSource>) {
                return "asset:" + value.logical_path;
            } else if constexpr (std::is_same_v<T, FragmentLayoutRealizationSource>) {
                return "fragment:" + value.source_url;
            } else {
                return "memory:" + value.source_url;
            }
        },
        source);
}

std::string source_path(const LayoutRealizationSource& source)
{
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, AssetLayoutRealizationSource>)
                return value.logical_path;
            else if constexpr (std::is_same_v<T, FragmentLayoutRealizationSource> ||
                               std::is_same_v<T, MemoryLayoutRealizationSource>)
                return value.source_url;
            else
                return {};
        },
        source);
}

std::string focused_state_slot_key(const core::MountedLayoutPresentationKey& key)
{
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::ReservedLayoutMountKey>) {
                return "reserved:" + std::to_string(static_cast<unsigned>(value.slot));
            } else if constexpr (std::is_same_v<T, core::RoomOverlayLayoutMountKey>) {
                return "room-overlay:" + value.room.text() + ":" + value.overlay.text();
            } else if constexpr (std::is_same_v<T, core::RoomPlacementLayoutMountKey>) {
                return "room-placement:" + value.room.text() + ":" + value.placement.text();
            } else {
                return "scoped:" + value.instance.text();
            }
        },
        key);
}

std::string sanitize_identifier(std::string value)
{
    for (char& ch : value) {
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '-' && ch != '_')
            ch = '_';
    }
    return value;
}

void replace_all(std::string& target, std::string_view token, std::string_view replacement)
{
    if (token.empty())
        return;
    std::size_t position = 0;
    while ((position = target.find(token, position)) != std::string::npos) {
        target.replace(position, token.size(), replacement);
        position += replacement.size();
    }
}

core::Result<std::string, core::Diagnostics>
focused_layout_source_text(const core::editor::TypedEditorLayoutSourceComponent& source,
                           const assets::AssetManager& assets, std::string_view usage)
{
    if (source.kind == core::editor::TypedEditorLayoutSourceComponent::Kind::Inline)
        return core::Result<std::string, core::Diagnostics>::success(source.value);
    auto text = assets.read_text(source.value);
    if (!text) {
        return core::Result<std::string, core::Diagnostics>::failure(
            {{.code = "layout_realizer.focused_source_unreadable",
              .message =
                  "Failed to read focused Layout " + std::string(usage) + ": " + text.error.message,
              .source_path = source.value}});
    }
    return core::Result<std::string, core::Diagnostics>::success(std::move(*text.value));
}

core::Result<std::string, core::Diagnostics>
focused_layout_document(const core::editor::TypedFocusedRoomLayoutDefinition& layout,
                        const assets::AssetManager& assets)
{
    auto rml = focused_layout_source_text(layout.rml, assets, "RML");
    auto rcss = focused_layout_source_text(layout.rcss, assets, "RCSS");
    if (!rml)
        return core::Result<std::string, core::Diagnostics>::failure(std::move(rml).error());
    if (!rcss)
        return core::Result<std::string, core::Diagnostics>::failure(std::move(rcss).error());
    std::string resolved_rcss = layout.rcss_prefix;
    if (!resolved_rcss.empty() && !rcss.value_if()->empty())
        resolved_rcss.push_back('\n');
    resolved_rcss += *rcss.value_if();
    const std::string style = "<style>" + resolved_rcss + "</style>";
    if (layout.layout_kind ==
        core::editor::TypedFocusedRoomLayoutDefinition::LayoutKind::Fragment) {
        if (layout.standalone_fragment_host) {
            return core::Result<std::string, core::Diagnostics>::success(
                "<rml><head>" + style +
                "</head><body><div id=\"nt-layout-preview-root\"><div "
                "id=\"nt-layout-preview-mount\">" +
                *rml.value_if() + "</div></div></body></rml>");
        }
        const std::string root = layout.default_parent.value_or("nt-layout-fragment-root");
        return core::Result<std::string, core::Diagnostics>::success(
            "<rml><head>" + style + "</head><body><div id=\"" + root + "\">" + *rml.value_if() +
            "</div></body></rml>");
    }
    std::string document = std::move(*rml.value_if());
    std::string lowered = document;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    if (const auto head_end = lowered.find("</head>"); head_end != std::string::npos) {
        document.insert(head_end, style);
        return core::Result<std::string, core::Diagnostics>::success(std::move(document));
    }
    if (const auto rml_start = lowered.find("<rml"); rml_start != std::string::npos) {
        if (const auto tag_end = lowered.find('>', rml_start); tag_end != std::string::npos) {
            document.insert(tag_end + 1, "<head>" + style + "</head>");
            return core::Result<std::string, core::Diagnostics>::success(std::move(document));
        }
    }
    document = "<rml><head>" + style + "</head><body>" + document + "</body></rml>";
    return core::Result<std::string, core::Diagnostics>::success(std::move(document));
}

} // namespace

LayoutRealizer::LayoutRealizer(assets::AssetManager& assets, RuntimeUI& runtime_ui)
    : m_assets(assets), m_owned_backend(std::make_unique<RuntimeUiLayoutBackend>(runtime_ui)),
      m_backend(*m_owned_backend)
{
}

LayoutRealizer::LayoutRealizer(assets::AssetManager& assets, Backend& backend,
                               BorrowedBackendForTesting) noexcept
    : m_assets(assets), m_backend(backend), m_require_resident_font_leases(false)
{
}

LayoutRealizer::~LayoutRealizer() = default;

core::Result<void, core::Diagnostics>
LayoutRealizer::validate_project(const core::CompiledProject& project) const
{
    return validate_project(project, m_assets);
}

core::Result<void, core::Diagnostics>
LayoutRealizer::validate_project(const core::CompiledProject& project,
                                 const assets::AssetManager& project_assets) const
{
    core::Diagnostics diagnostics;
    const auto validate_asset = [&](const core::AssetId& asset_id, const core::LayoutId& layout,
                                    std::string_view usage) {
        const auto* asset = project.find_asset(asset_id);
        if (!asset) {
            diagnostics.push_back({.code = "layout_realizer.asset_missing",
                                   .message = "operation=validate layout=" + layout.text() +
                                              " source=asset:" + asset_id.text() +
                                              " owner=unknown plane=unknown: missing " +
                                              std::string(usage) + " asset"});
            return;
        }
        const std::string logical_path = "project:/" + asset->path;
        if (!project_assets.exists(logical_path)) {
            diagnostics.push_back({.code = "layout_realizer.asset_unreadable",
                                   .message = "operation=validate layout=" + layout.text() +
                                              " source=asset:" + logical_path +
                                              " owner=unknown plane=unknown: unreadable " +
                                              std::string(usage) + " asset",
                                   .source_path = logical_path});
        }
    };
    const auto validate_source = [&](const core::compiled::LayoutSource& source,
                                     const core::LayoutId& layout, std::string_view usage) {
        if (const auto* asset = std::get_if<core::compiled::AssetLayoutSource>(&source))
            validate_asset(asset->asset, layout, usage);
    };

    for (const auto& layout : project.layouts()) {
        validate_source(layout.rml, layout.id, "RML");
        validate_source(layout.rcss, layout.id, "RCSS");
        validate_source(layout.lua, layout.id, "Lua");
        for (const auto& asset : layout.dependencies.fonts)
            validate_asset(asset, layout.id, "font dependency");
        for (const auto& asset : layout.dependencies.images)
            validate_asset(asset, layout.id, "image dependency");
        for (const auto& logical_path : layout.dependencies.scripts) {
            if (!project_assets.exists(logical_path)) {
                diagnostics.push_back(
                    {.code = "layout_realizer.script_dependency_unreadable",
                     .message = "operation=validate layout=" + layout.id.text() +
                                " source=script:" + logical_path +
                                " owner=unknown plane=unknown: unreadable script dependency",
                     .source_path = logical_path});
            }
        }
        for (const auto& asset : layout.dependencies.stylesheets)
            validate_asset(asset, layout.id, "stylesheet dependency");
    }
    if (!diagnostics.empty())
        return core::Result<void, core::Diagnostics>::failure(std::move(diagnostics));
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
LayoutRealizer::bind_session(const core::CompiledProject& project, HostGeneration generation)
{
    if (m_project && m_project != &project && !m_realized.empty()) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "layout_realizer.project_replace_with_live_realizations",
              .message = "operation=bind-session layout=unknown instance=unknown "
                         "source=project-resource owner=unknown plane=unknown: project replacement "
                         "requires logical Layout teardown first"}});
    }
    m_project = &project;
    m_host_generation = generation;
    return core::Result<void, core::Diagnostics>::success();
}

void LayoutRealizer::clear_session() noexcept
{
    m_project = nullptr;
    m_host_generation.reset();
    m_realized.clear();
    m_backend.set_system_layout_documents({});
}

core::Result<void, core::Diagnostics>
LayoutRealizer::realize_authored_preview(AuthoredPreviewRequest request)
{
    const std::string document_id(authored_preview_document_id());
    if (request.rml.empty()) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "layout_realizer.authored_preview_empty",
              .message = "Authored Layout preview RML must not be empty",
              .source_path = request.source_url}});
    }

    const core::MountedLayoutPolicy policy{
        .plane = core::PresentationPlane::GameUi,
        .local_order = 0,
        .clock = core::LayoutClockDomain::Gameplay,
        .input = core::LayoutInputMode::Normal,
        .gameplay_pause = core::GameplayPausePolicy::Continue,
        .visibility = core::LayoutVisibility::Visible,
        .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
        .entrance_operation = std::nullopt,
        .exit_operation = std::nullopt,
    };
    const auto composition_group =
        layout_composition_group(core::PresentationCompositionGroup::Interface);

    if (m_backend.document_exists(document_id) && !m_backend.unload(document_id)) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "layout_realizer.authored_preview_unload_failed",
              .message = "Failed to replace the existing authored Layout preview",
              .source_path = request.source_url}});
    }
    if (!m_backend.load_memory(document_id, request.rml, request.source_url, policy,
                               composition_group, core::MountedLayoutOwner::Gameplay,
                               request.scale_policy, 0)) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "layout_realizer.authored_preview_load_failed",
              .message = "Failed to realize authored Layout preview in its scale-domain context",
              .source_path = request.source_url}});
    }
    if (!m_backend.set_visible(document_id, true)) {
        (void)m_backend.unload(document_id);
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "layout_realizer.authored_preview_visibility_failed",
              .message = "Failed to show the authored Layout preview",
              .source_path = request.source_url}});
    }
    return core::Result<void, core::Diagnostics>::success();
}

void LayoutRealizer::clear_authored_preview() noexcept
{
    const std::string document_id(authored_preview_document_id());
    if (m_backend.document_exists(document_id))
        (void)m_backend.unload(document_id);
}

core::Result<void, core::Diagnostics> LayoutRealizer::stage_focused_preview(
    const std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& layouts)
{
    return stage_focused_preview_impl(layouts, nullptr, {}, nullptr, nullptr, nullptr);
}

core::Result<void, core::Diagnostics> LayoutRealizer::stage_focused_preview(
    const std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& layouts,
    const core::RoomId& focused_room)
{
    return stage_focused_preview_impl(layouts, nullptr, {}, nullptr, &focused_room, nullptr);
}

core::Result<void, core::Diagnostics> LayoutRealizer::stage_focused_preview(
    const std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& layouts,
    const core::RoomId& focused_room,
    const std::unordered_map<std::string, core::PresentationLayoutRoomGeometry>& room_geometries)
{
    return stage_focused_preview_impl(layouts, nullptr, {}, nullptr, &focused_room,
                                      &room_geometries);
}

core::Result<void, core::Diagnostics> LayoutRealizer::stage_focused_preview(
    const std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& layouts,
    script::ScriptRuntime& scripts, script::ScriptEnvironmentHandle environment,
    const runtime::RuntimeCapabilitySet& capabilities)
{
    return stage_focused_preview_impl(layouts, &scripts, environment, &capabilities, nullptr,
                                      nullptr);
}

core::Result<void, core::Diagnostics> LayoutRealizer::stage_focused_preview(
    const std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& layouts,
    script::ScriptRuntime& scripts, script::ScriptEnvironmentHandle environment,
    const runtime::RuntimeCapabilitySet& capabilities, const core::RoomId& focused_room,
    const std::unordered_map<std::string, core::PresentationLayoutRoomGeometry>& room_geometries)
{
    return stage_focused_preview_impl(layouts, &scripts, environment, &capabilities, &focused_room,
                                      &room_geometries);
}

core::Result<void, core::Diagnostics> LayoutRealizer::stage_focused_preview_impl(
    const std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& layouts,
    script::ScriptRuntime* scripts, script::ScriptEnvironmentHandle environment,
    const runtime::RuntimeCapabilitySet* capabilities, const core::RoomId* focused_room,
    const std::unordered_map<std::string, core::PresentationLayoutRoomGeometry>* room_geometries)
{
    rollback_focused_preview();
    script::ScriptRuntime::ScopedEnvironmentActivation activation;
    if (scripts != nullptr)
        activation = scripts->activate_environment(environment);
    if (scripts != nullptr && !activation) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "layout_realizer.focused_lua_environment_invalid",
              .message = "Focused Layout Lua environment is not active"}});
    }
    if (scripts != nullptr && capabilities != nullptr)
        scripts->replace_runtime_capabilities(*capabilities);
    struct ClearCapabilities final {
        script::ScriptRuntime* scripts;
        ~ClearCapabilities()
        {
            if (scripts != nullptr)
                scripts->clear_runtime_capabilities();
        }
    } clear_capabilities{scripts};
    std::bitset<layout_surface_producer_capacity> panel_slots;
    if (m_layout_surface_slot_reserved)
        for (std::uint16_t slot = 0; slot < layout_surface_producer_capacity; ++slot)
            if (m_layout_surface_slot_reserved(slot))
                panel_slots.set(slot);
    for (const auto& [_, realized] : m_realized)
        if (realized.desired.composition_group == core::PresentationCompositionGroup::LayoutSurface)
            panel_slots.set(realized.compatibility_group);
    for (const auto& [_, surface] : m_focused_committed_surfaces)
        panel_slots.set(surface.second);
    ++m_focused_candidate_generation;
    for (std::size_t index = 0; index < layouts.size(); ++index) {
        const auto& layout = layouts[index];
        std::optional<std::string> authored_document;
        if (layout.source_kind ==
            core::editor::TypedFocusedRoomLayoutDefinition::SourceKind::Authored) {
            auto prepared = focused_layout_document(layout, m_assets);
            if (!prepared) {
                rollback_focused_preview();
                return core::Result<void, core::Diagnostics>::failure(std::move(prepared).error());
            }
            authored_document = std::move(*prepared.value_if());
        }
        const std::string document_id = "focused://candidate/" +
                                        std::to_string(m_focused_candidate_generation) + "/" +
                                        layout.instance_id + "/" + std::to_string(index);
        m_focused_candidate_documents.push_back(document_id);
        const bool game_hud =
            layout.mount_kind == core::editor::TypedFocusedRoomLayoutDefinition::MountKind::GameHud;
        const auto committed_policy =
            game_hud ? core::reserved_layout_policy(core::compiled::LayoutSlot::Hud)
                     : core::room_overlay_policy(layout.order, layout.visible);
        auto staging_policy = committed_policy;
        staging_policy.visibility = core::LayoutVisibility::Hidden;
        m_focused_candidate_visibility.insert_or_assign(document_id, committed_policy.visibility);
        const auto composition = layout.surface_node
                                     ? core::PresentationCompositionGroup::LayoutSurface
                                 : game_hud ? core::PresentationCompositionGroup::Interface
                                            : core::PresentationCompositionGroup::World;
        const auto composition_group = layout_composition_group(composition);
        std::uint16_t compatibility_group = 0;
        if (layout.surface_node) {
            std::size_t slot = 0;
            while (slot < panel_slots.size() && panel_slots.test(slot))
                ++slot;
            if (slot == panel_slots.size()) {
                rollback_focused_preview();
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "stage.layout_surface_pass_capacity",
                      .message = "Focused LayoutSurface producer reservations are exhausted"}});
            }
            compatibility_group = static_cast<std::uint16_t>(slot);
            panel_slots.set(slot);
            m_focused_candidate_surfaces.emplace(*layout.surface_node,
                                                 std::pair{document_id, compatibility_group});
        } else if (layout.synthetic_semantic_mount) {
            // Isolate semantic focused preview mounts into separate RmlUi contexts so mount-local
            // HUD data models cannot share state across copies.
            compatibility_group = static_cast<std::uint16_t>(index + 1);
        }

        if (layout.synthetic_semantic_mount) {
            if (!layout.layout_id) {
                rollback_focused_preview();
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "layout_realizer.focused_semantic_layout_missing",
                      .message = "Synthetic focused Layout Mount requires a Layout ID",
                      .source_path = layout.source_url}});
            }
            auto layout_id = core::LayoutId::create(*layout.layout_id);
            if (!layout_id) {
                rollback_focused_preview();
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "layout_realizer.focused_semantic_identity_invalid",
                      .message = "Synthetic focused Layout Mount identity is invalid",
                      .source_path = layout.source_url}});
            }

            std::optional<core::PresentationOwner> semantic_owner;
            std::optional<core::MountedLayoutPresentationKey> semantic_key;
            if (focused_room != nullptr &&
                layout.mount_kind ==
                    core::editor::TypedFocusedRoomLayoutDefinition::MountKind::RoomOverlay) {
                if (!layout.overlay_id) {
                    rollback_focused_preview();
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "layout_realizer.focused_overlay_identity_missing",
                          .message = "Focused Room overlay Layout requires an Overlay ID",
                          .source_path = layout.source_url}});
                }
                auto overlay_id = core::RoomOverlayId::create(*layout.overlay_id);
                if (!overlay_id) {
                    rollback_focused_preview();
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "layout_realizer.focused_overlay_identity_invalid",
                          .message = "Focused Room overlay identity is invalid",
                          .source_path = layout.source_url}});
                }
                semantic_owner =
                    core::PresentationOwner{core::RoomPresentationOwner{*focused_room}};
                semantic_key = core::MountedLayoutPresentationKey{
                    core::RoomOverlayLayoutMountKey{*focused_room, *overlay_id.value_if()}};
            } else if (focused_room != nullptr &&
                       layout.mount_kind == core::editor::TypedFocusedRoomLayoutDefinition::
                                                MountKind::RoomPlacement) {
                if (!layout.placement_id) {
                    rollback_focused_preview();
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "layout_realizer.focused_placement_identity_missing",
                          .message = "Focused Room placement Layout requires a Placement ID",
                          .source_path = layout.source_url}});
                }
                auto placement_id = core::RoomPlacementId::create(*layout.placement_id);
                if (!placement_id) {
                    rollback_focused_preview();
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "layout_realizer.focused_placement_identity_invalid",
                          .message = "Focused Room placement identity is invalid",
                          .source_path = layout.source_url}});
                }
                semantic_owner =
                    core::PresentationOwner{core::RoomPresentationOwner{*focused_room}};
                semantic_key = core::MountedLayoutPresentationKey{
                    core::RoomPlacementLayoutMountKey{*focused_room, *placement_id.value_if()}};
            } else if (focused_room != nullptr && game_hud) {
                semantic_owner = core::PresentationOwner{
                    core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)}};
                semantic_key = core::MountedLayoutPresentationKey{
                    core::ReservedLayoutMountKey{core::compiled::LayoutSlot::Hud}};
            } else {
                if (layout.mount_kind !=
                    core::editor::TypedFocusedRoomLayoutDefinition::MountKind::GameHud) {
                    rollback_focused_preview();
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "layout_realizer.focused_room_context_missing",
                          .message = "Focused Room Layout mount requires a Room preview context",
                          .source_path = layout.source_url}});
                }
                auto scoped = core::ScopedLayoutInstanceId::create(
                    "focused-preview-" +
                    (layout.surface_node ? layout.instance_id : *layout.layout_id));
                if (!scoped) {
                    rollback_focused_preview();
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "layout_realizer.focused_semantic_identity_invalid",
                          .message = "Synthetic focused Layout Mount identity is invalid",
                          .source_path = layout.source_url}});
                }
                semantic_owner = core::PresentationOwner{
                    core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)}};
                semantic_key = core::MountedLayoutPresentationKey{
                    core::ScopedLayoutMountKey{std::move(*scoped.value_if())}};
            }

            if (!semantic_owner || !semantic_key) {
                rollback_focused_preview();
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "layout_realizer.focused_semantic_identity_invalid",
                      .message = "Synthetic focused Layout Mount identity is incomplete",
                      .source_path = layout.source_url}});
            }
            const auto state_key = focused_state_slot_key(*semantic_key);
            std::vector<core::PresentationLayoutStateValue> state_values;
            if (layout.contract.state) {
                const std::vector<core::LayoutStateScope> scopes =
                    std::holds_alternative<core::RoomPresentationOwner>(*semantic_owner)
                        ? std::vector{core::LayoutStateScope::Room, core::LayoutStateScope::Session}
                        : std::vector{core::LayoutStateScope::Session};
                FocusedPreviewStateSlot candidate_slot{
                    .layout_id = *layout.layout_id,
                    .shape = *layout.contract.state,
                    .seed = layout.preview_state,
                    .values = {},
                };
                candidate_slot.values.reserve(scopes.size());
                for (const auto scope : scopes)
                    candidate_slot.values.push_back({scope, layout.preview_state});

                const auto slot = m_focused_preview_state.find(state_key);
                const bool same_scopes =
                    slot != m_focused_preview_state.end() &&
                    slot->second.values.size() == candidate_slot.values.size() &&
                    std::equal(slot->second.values.begin(), slot->second.values.end(),
                               candidate_slot.values.begin(),
                               [](const auto& left, const auto& right) {
                                   return left.scope == right.scope;
                               });
                if (slot != m_focused_preview_state.end() && same_scopes &&
                    slot->second.layout_id == *layout.layout_id &&
                    slot->second.shape == *layout.contract.state &&
                    slot->second.seed == layout.preview_state)
                    candidate_slot = slot->second;
                state_values = candidate_slot.values;
                m_focused_candidate_state.insert_or_assign(state_key, std::move(candidate_slot));
            } else {
                m_focused_candidate_state.insert_or_assign(state_key, std::nullopt);
            }

            std::vector<core::LayoutSignalId> connected_signals;
            if (focused_room == nullptr) {
                connected_signals.reserve(layout.contract.signals.size());
                for (const auto& signal : layout.contract.signals)
                    connected_signals.push_back(signal.id);
            }

            std::vector<std::string> declared_feed_ports;
            declared_feed_ports.reserve(layout.contract.feeds.size());
            for (const auto& port : layout.contract.feeds)
                declared_feed_ports.push_back(port.id);
            const bool allow_camera_feeds =
                focused_room == nullptr && layout.synthetic_semantic_mount &&
                layout.mount_kind ==
                    core::editor::TypedFocusedRoomLayoutDefinition::MountKind::GameHud &&
                !layout.placement_id.has_value() && !layout.overlay_id.has_value();

            presentation::RuntimeMountedLayout semantic_mount{
                .mounted = {.instance = core::MountedLayoutInstanceId::from_number(index + 1),
                            .layout = std::move(*layout_id.value_if()),
                            .owner = core::MountedLayoutOwner::Gameplay,
                            .policy = committed_policy,
                            .scale_overrides = {}},
                .source = presentation::RuntimeLayoutProjectSource{},
                .system_role = std::nullopt,
                .semantic_owner = std::move(*semantic_owner),
                .semantic_key = std::move(*semantic_key),
                .occurrence =
                    core::LayoutMountOccurrenceId::from_number(m_focused_candidate_generation),
                .inputs = layout.preview_inputs,
                .connected_signals = std::move(connected_signals),
                .state_shape = layout.contract.state,
                .state_values = std::move(state_values),
                .material_parameters = {},
                .material_textures = {},
                .material_camera_zoom = 1.0,
                .trigger_context = std::nullopt,
                .composition_group = composition,
                .publication_revision = core::PresentationSnapshotRevision::from_number(0),
                .room_geometry = std::nullopt,
                .hud_values = layout.preview_hud,
                .hud_connected = false,
                .declared_feed_ports = std::move(declared_feed_ports),
                .allow_camera_feeds = allow_camera_feeds,
            };
            if (layout.mount_kind ==
                    core::editor::TypedFocusedRoomLayoutDefinition::MountKind::RoomPlacement &&
                layout.placement_id && room_geometries != nullptr) {
                const auto geometry = room_geometries->find(*layout.placement_id);
                if (geometry != room_geometries->end())
                    semantic_mount.room_geometry = geometry->second;
            }
            if (!m_backend.set_mount_context(document_id, semantic_mount)) {
                rollback_focused_preview();
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "layout_realizer.focused_mount_context_failed",
                      .message = "Failed to publish synthetic focused Layout Mount Context",
                      .source_path = layout.source_url}});
            }
            m_focused_candidate_mounts.insert_or_assign(document_id, std::move(semantic_mount));
            m_focused_candidate_contracts.insert_or_assign(document_id, layout.contract);
        }

        if (layout.script_enabled && layout.contains_dedicated_lua_source) {
            if (scripts == nullptr || capabilities == nullptr) {
                rollback_focused_preview();
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "layout_realizer.focused_lua_runtime_missing",
                      .message = "Focused Layout Lua requires a candidate ScriptRuntime",
                      .source_path = layout.source_url}});
            }
            const bool inline_source =
                layout.lua.kind == core::editor::TypedEditorLayoutSourceComponent::Kind::Inline;
            runtime::ScriptInvocationRequest request{
                .source = inline_source ? layout.lua.value : std::string{},
                .chunk_name = "focused-layout:" + layout.instance_id,
                .owner = std::nullopt,
                .invocation = std::nullopt,
                .source_context = {},
                .result_kind = runtime::ScriptInvocationResultKind::None,
                .asset_path =
                    inline_source ? std::nullopt : std::optional<std::string>{layout.lua.value}};
            core::Diagnostics invocation_diagnostics;
            const bool executed = m_backend.with_layout_invocation(document_id, [&]() {
                auto result = scripts->invoke_in_environment(environment, request, *capabilities);
                if (result)
                    return true;
                invocation_diagnostics.push_back(
                    {.code = "layout_realizer.focused_dedicated_lua_failed",
                     .message = result.error().message,
                     .source_path = layout.source_url});
                return false;
            });
            // Synchronous invocation clears its capability set on exit. RML
            // load callbacks must retain the same restricted initialization
            // authority, rather than run outside the admitted profile.
            if (capabilities->profile() ==
                runtime::RuntimeCapabilityProfile::StaticLayoutInitialization)
                scripts->replace_runtime_capabilities(*capabilities);
            if (!executed) {
                rollback_focused_preview();
                if (invocation_diagnostics.empty()) {
                    invocation_diagnostics.push_back(
                        {.code = "layout_realizer.focused_layout_invocation_failed",
                         .message = "Focused Layout invocation scope could not be established",
                         .source_path = layout.source_url});
                }
                return core::Result<void, core::Diagnostics>::failure(
                    std::move(invocation_diagnostics));
            }
        }

        bool loaded = false;
        switch (layout.source_kind) {
        case core::editor::TypedFocusedRoomLayoutDefinition::SourceKind::BuiltinGameHud:
            loaded = m_backend.load_path(document_id, "system:/ui/runtime/runtime_game.rml",
                                         staging_policy, composition_group,
                                         core::MountedLayoutOwner::Gameplay, layout.scale_policy,
                                         compatibility_group, layout.surface_size);
            break;
        case core::editor::TypedFocusedRoomLayoutDefinition::SourceKind::Authored:
            loaded = authored_document && !authored_document->empty() &&
                     m_backend.load_memory(document_id, *authored_document, layout.source_url,
                                           staging_policy, composition_group,
                                           core::MountedLayoutOwner::Gameplay, layout.scale_policy,
                                           compatibility_group, layout.surface_size);
            break;
        }
        if (!loaded || !m_backend.set_visible(document_id, false)) {
            rollback_focused_preview();
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "layout_realizer.focused_stage_failed",
                  .message = "Failed to stage focused Layout candidate",
                  .source_path = layout.source_url}});
        }
    }
    for (std::size_t index = 0; index < m_focused_candidate_documents.size(); ++index) {
        if (layouts[index].synthetic_semantic_mount ||
            (capabilities && capabilities->profile() ==
                                 runtime::RuntimeCapabilityProfile::StaticLayoutInitialization))
            continue;
        const auto& document_id = m_focused_candidate_documents[index];
        if (!m_backend.set_visible(document_id, true) ||
            !m_backend.set_visible(document_id, false)) {
            rollback_focused_preview();
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "layout_realizer.focused_visibility_prepare_failed",
                  .message = "Failed to prepare focused Layout visibility publication"}});
        }
    }
    if (!m_backend.apply_order(m_focused_candidate_documents)) {
        rollback_focused_preview();
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "layout_realizer.focused_order_prepare_failed",
              .message = "Failed to prepare focused Layout ordering publication"}});
    }
    return core::Result<void, core::Diagnostics>::success();
}

void LayoutRealizer::commit_focused_preview() noexcept
{
    auto previous_documents = std::move(m_focused_committed_documents);
    m_focused_committed_documents = std::move(m_focused_candidate_documents);
    m_focused_candidate_documents.clear();
    m_focused_committed_surfaces = std::move(m_focused_candidate_surfaces);
    m_focused_candidate_surfaces.clear();
    m_focused_committed_visibility = std::move(m_focused_candidate_visibility);
    m_focused_candidate_visibility.clear();
    m_focused_committed_mounts = std::move(m_focused_candidate_mounts);
    m_focused_candidate_mounts.clear();
    m_focused_committed_contracts = std::move(m_focused_candidate_contracts);
    m_focused_candidate_contracts.clear();
    std::unordered_map<std::string, FocusedPreviewStateSlot> next_preview_state;
    next_preview_state.reserve(m_focused_candidate_state.size());
    for (auto& [state_key, slot] : m_focused_candidate_state) {
        if (slot)
            next_preview_state.insert_or_assign(state_key, std::move(*slot));
    }
    m_focused_preview_state = std::move(next_preview_state);
    m_focused_candidate_state.clear();

    // Show handlers may commit state, so their exact mount and Slot must already be live.
    for (const auto& document_id : m_focused_committed_documents) {
        const auto visibility = m_focused_committed_visibility.find(document_id);
        const bool visible = visibility != m_focused_committed_visibility.end() &&
                             visibility->second == core::LayoutVisibility::Visible;
        (void)m_backend.set_visible(document_id, visible);
    }
    for (const auto& document_id : previous_documents) {
        m_backend.clear_mount_context(document_id);
        if (m_backend.document_exists(document_id))
            (void)m_backend.unload(document_id);
    }
    (void)m_backend.apply_order(m_focused_committed_documents);
}

void LayoutRealizer::rollback_focused_preview() noexcept
{
    for (const auto& document_id : m_focused_candidate_documents) {
        m_backend.clear_mount_context(document_id);
        if (m_backend.document_exists(document_id))
            (void)m_backend.unload(document_id);
    }
    m_focused_candidate_documents.clear();
    m_focused_candidate_surfaces.clear();
    m_focused_candidate_visibility.clear();
    m_focused_candidate_mounts.clear();
    m_focused_candidate_contracts.clear();
    m_focused_candidate_state.clear();
}

void LayoutRealizer::clear_focused_preview() noexcept
{
    rollback_focused_preview();
    for (const auto& document_id : m_focused_committed_documents) {
        m_backend.clear_mount_context(document_id);
        if (m_backend.document_exists(document_id))
            (void)m_backend.unload(document_id);
    }
    m_focused_committed_documents.clear();
    m_focused_committed_surfaces.clear();
    m_focused_committed_visibility.clear();
    m_focused_committed_mounts.clear();
    m_focused_committed_contracts.clear();
    m_focused_preview_state.clear();
}

std::optional<std::string> LayoutRealizer::focused_surface_document(core::StageOccurrenceId node,
                                                                    bool candidate) const
{
    const auto& surfaces = candidate ? m_focused_candidate_surfaces : m_focused_committed_surfaces;
    const auto found = surfaces.find(node);
    return found == surfaces.end() ? std::nullopt : std::optional{found->second.first};
}

bool LayoutRealizer::submit_focused_preview_input(const core::RuntimeInputMessage& input)
{
    const auto find_mount = [&](const core::PresentationOwner& owner,
                                const core::MountedLayoutPresentationKey& key,
                                core::LayoutMountOccurrenceId occurrence) {
        return std::find_if(m_focused_committed_mounts.begin(), m_focused_committed_mounts.end(),
                            [&](const auto& entry) {
                                const auto& mount = entry.second;
                                return mount.semantic_owner && *mount.semantic_owner == owner &&
                                       mount.semantic_key && *mount.semantic_key == key &&
                                       mount.occurrence && *mount.occurrence == occurrence;
                            });
    };

    if (const auto* value = input.get_if<core::CommitLayoutStateInput>()) {
        const auto found = find_mount(value->owner, value->key, value->occurrence);
        if (found == m_focused_committed_mounts.end() || !found->second.state_shape ||
            !found->second.semantic_key ||
            !core::persistable_value_matches(*found->second.state_shape, value->value))
            return false;
        const auto state_key = focused_state_slot_key(*found->second.semantic_key);
        auto slot = m_focused_preview_state.find(state_key);
        if (slot == m_focused_preview_state.end() ||
            slot->second.shape != *found->second.state_shape)
            return false;
        const auto slot_value =
            std::find_if(slot->second.values.begin(), slot->second.values.end(),
                         [&](const auto& candidate) { return candidate.scope == value->scope; });
        const auto mount_value =
            std::find_if(found->second.state_values.begin(), found->second.state_values.end(),
                         [&](const auto& candidate) { return candidate.scope == value->scope; });
        if (slot_value == slot->second.values.end() ||
            mount_value == found->second.state_values.end())
            return false;
        slot_value->value = value->value;
        mount_value->value = value->value;
        return m_backend.set_mount_context(found->first, found->second);
    }

    if (const auto* value = input.get_if<core::ClearLayoutStateInput>()) {
        const auto found = find_mount(value->owner, value->key, value->occurrence);
        if (found == m_focused_committed_mounts.end() || !found->second.state_shape ||
            !found->second.semantic_key)
            return false;
        const auto state_key = focused_state_slot_key(*found->second.semantic_key);
        auto slot = m_focused_preview_state.find(state_key);
        if (slot == m_focused_preview_state.end() ||
            slot->second.shape != *found->second.state_shape)
            return false;
        const auto slot_value =
            std::find_if(slot->second.values.begin(), slot->second.values.end(),
                         [&](const auto& candidate) { return candidate.scope == value->scope; });
        const auto mount_value =
            std::find_if(found->second.state_values.begin(), found->second.state_values.end(),
                         [&](const auto& candidate) { return candidate.scope == value->scope; });
        if (slot_value == slot->second.values.end() ||
            mount_value == found->second.state_values.end())
            return false;
        slot_value->value = found->second.state_shape->default_value;
        mount_value->value = found->second.state_shape->default_value;
        return m_backend.set_mount_context(found->first, found->second);
    }

    if (const auto* value = input.get_if<core::LayoutSignalInput>()) {
        const auto found = find_mount(value->owner, value->key, value->occurrence);
        if (found == m_focused_committed_mounts.end() ||
            std::find(found->second.connected_signals.begin(),
                      found->second.connected_signals.end(),
                      value->signal) == found->second.connected_signals.end())
            return false;
        const auto contract = m_focused_committed_contracts.find(found->first);
        if (contract == m_focused_committed_contracts.end())
            return false;
        const auto definition =
            std::find_if(contract->second.signals.begin(), contract->second.signals.end(),
                         [&](const auto& candidate) { return candidate.id == value->signal; });
        if (definition == contract->second.signals.end())
            return false;
        std::vector<core::LayoutSignalFieldId> seen;
        seen.reserve(value->fields.size());
        for (const auto& field : value->fields) {
            if (std::find(seen.begin(), seen.end(), field.field) != seen.end())
                return false;
            seen.push_back(field.field);
            const auto field_definition =
                std::find_if(definition->fields.begin(), definition->fields.end(),
                             [&](const auto& candidate) { return candidate.id == field.field; });
            if (field_definition == definition->fields.end() ||
                !core::layout_contract_value_matches(field_definition->shape, field.value))
                return false;
        }
        for (const auto& field : definition->fields) {
            if (field.required && std::find(seen.begin(), seen.end(), field.id) == seen.end())
                return false;
        }
        return true;
    }

    return false;
}

core::Result<void, core::Diagnostics>
LayoutRealizer::reconcile_layouts(const std::vector<RuntimeMountedLayout>& desired,
                                  const presentation::LayoutPublicationAdmission& admit)
{
    return reconcile(desired, false, admit);
}

LayoutRealizationResult LayoutRealizer::apply_layout_realization(LayoutRealizationRequest request)
{
    return std::visit(
        [this](auto&& value) -> LayoutRealizationResult {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, RealizeLayoutRequest>) {
                RuntimeMountedLayout desired{.mounted = value.mounted,
                                             .source = value.source,
                                             .system_role = std::nullopt,
                                             .semantic_owner = std::nullopt,
                                             .semantic_key = std::nullopt,
                                             .occurrence = std::nullopt,
                                             .inputs = {},
                                             .connected_signals = {},
                                             .state_shape = std::nullopt,
                                             .state_values = {},
                                             .material_parameters = {},
                                             .material_textures = {},
                                             .material_camera_zoom = 1.0,
                                             .trigger_context = std::nullopt,
                                             .composition_group = value.composition_group,
                                             .publication_revision = value.publication_revision,
                                             .room_geometry = std::nullopt};
                if (!m_host_generation || value.host_generation != *m_host_generation)
                    return stale_result(value.host_generation, value.mounted.instance, &desired,
                                        "realize");

                const auto previous = m_realized.find(value.mounted.instance.number());
                LayoutRealizationDisposition disposition = LayoutRealizationDisposition::Created;
                if (previous != m_realized.end()) {
                    const auto& old = previous->second.requested();
                    if (old.mounted.layout != desired.mounted.layout ||
                        old.source != desired.source)
                        disposition = LayoutRealizationDisposition::Replaced;
                    else if (old.mounted.owner != desired.mounted.owner ||
                             old.mounted.policy != desired.mounted.policy ||
                             old.mounted.scale_overrides != desired.mounted.scale_overrides ||
                             old.system_role != desired.system_role ||
                             old.semantic_owner != desired.semantic_owner ||
                             old.semantic_key != desired.semantic_key ||
                             old.occurrence != desired.occurrence || old.inputs != desired.inputs ||
                             old.connected_signals != desired.connected_signals ||
                             old.composition_group != desired.composition_group ||
                             old.publication_revision != desired.publication_revision)
                        disposition = LayoutRealizationDisposition::Updated;
                    else
                        disposition = LayoutRealizationDisposition::Unchanged;
                }

                std::vector<RuntimeMountedLayout> next;
                next.reserve(m_realized.size() + (previous == m_realized.end() ? 1 : 0));
                for (const auto& [_, realized] : m_realized) {
                    if (realized.desired.mounted.instance != value.mounted.instance)
                        next.push_back(realized.requested());
                }
                next.push_back(std::move(desired));
                auto reconciled = reconcile(std::move(next), false);
                if (!reconciled) {
                    return {.disposition = LayoutRealizationDisposition::Failed,
                            .instance = value.mounted.instance,
                            .document_id = {},
                            .affected_count = 0,
                            .diagnostics = std::move(reconciled).error()};
                }
                return {.disposition = disposition,
                        .instance = value.mounted.instance,
                        .document_id = document_id(value.mounted.instance).value_or(std::string{}),
                        .affected_count = disposition == LayoutRealizationDisposition::Unchanged
                                              ? std::size_t{0}
                                              : std::size_t{1},
                        .diagnostics = {}};
            } else if constexpr (std::is_same_v<T, RemoveLayoutRealizationRequest>) {
                if (!m_host_generation || value.host_generation != *m_host_generation)
                    return stale_result(value.host_generation, value.instance, nullptr, "remove");
                const auto previous = m_realized.find(value.instance.number());
                if (previous == m_realized.end()) {
                    return {.disposition = LayoutRealizationDisposition::Removed,
                            .instance = value.instance,
                            .document_id = {},
                            .affected_count = 0,
                            .diagnostics = {}};
                }
                const auto removed_document = previous->second.document_id;
                std::vector<RuntimeMountedLayout> next;
                next.reserve(m_realized.size() - 1);
                for (const auto& [_, realized] : m_realized) {
                    if (realized.desired.mounted.instance != value.instance)
                        next.push_back(realized.requested());
                }
                auto reconciled = reconcile(std::move(next), false);
                if (!reconciled) {
                    return {.disposition = LayoutRealizationDisposition::Failed,
                            .instance = value.instance,
                            .document_id = removed_document,
                            .affected_count = 0,
                            .diagnostics = std::move(reconciled).error()};
                }
                return {.disposition = LayoutRealizationDisposition::Removed,
                        .instance = value.instance,
                        .document_id = removed_document,
                        .affected_count = 1,
                        .diagnostics = {}};
            } else {
                if (!m_host_generation || value.host_generation != *m_host_generation)
                    return stale_result(value.host_generation, std::nullopt, nullptr, "recreate");
                if (value.backend_generation < m_backend_generation) {
                    LayoutRealizationResult result;
                    result.disposition = LayoutRealizationDisposition::RejectedStale;
                    result.diagnostics.push_back(
                        {.code = "layout_realizer.stale_backend_generation",
                         .message =
                             "operation=recreate layout=unknown instance=unknown "
                             "source=unknown owner=unknown plane=unknown: backend generation " +
                             std::to_string(value.backend_generation.number()) +
                             " is older than active generation " +
                             std::to_string(m_backend_generation.number())});
                    return result;
                }
                std::vector<RuntimeMountedLayout> desired;
                desired.reserve(m_realized.size());
                for (const auto& [_, realized] : m_realized)
                    desired.push_back(realized.requested());
                auto reconciled = reconcile(std::move(desired), true);
                if (!reconciled) {
                    return {.disposition = LayoutRealizationDisposition::Failed,
                            .instance = std::nullopt,
                            .document_id = {},
                            .affected_count = 0,
                            .diagnostics = std::move(reconciled).error()};
                }
                m_backend_generation = value.backend_generation;
                return {.disposition = LayoutRealizationDisposition::Recreated,
                        .instance = std::nullopt,
                        .document_id = {},
                        .affected_count = m_realized.size(),
                        .diagnostics = {}};
            }
        },
        std::move(request));
}

core::Result<void, core::Diagnostics>
LayoutRealizer::apply_policy(core::MountedLayoutInstanceId instance,
                             core::MountedLayoutPolicy policy,
                             LayoutCompositionGroup composition_group)
{
    const auto found = m_realized.find(instance.number());
    if (found == m_realized.end()) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "layout_realizer.instance_missing",
              .message =
                  "operation=policy layout=unknown instance=" + std::to_string(instance.number()) +
                  " source=unknown owner=unknown plane=unknown: realization is missing"}});
    }
    auto& realized = found->second;
    auto desired = realized.desired;
    desired.mounted.policy = policy;
    auto scale_policy = resolve_scale_policy(desired);
    if (!scale_policy)
        return core::Result<void, core::Diagnostics>::failure(std::move(scale_policy).error());
    if (!m_backend.apply_policy(realized.document_id, policy, composition_group,
                                realized.desired.mounted.owner, *scale_policy.value_if(),
                                realized.compatibility_group, realized.desired.surface_size)) {
        const LayoutRealizationSource source = realized.desired.source;
        return core::Result<void, core::Diagnostics>::failure(
            {diagnostic("layout_realizer.policy_failed", "policy", &realized.desired, &source,
                        "RuntimeUI rejected Layout policy")});
    }
    realized.desired.mounted.policy = std::move(policy);
    realized.scale_policy = std::move(*scale_policy.value_if());
    realized.composition_group = composition_group;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
LayoutRealizer::set_visible(core::MountedLayoutInstanceId instance, bool visible)
{
    const auto found = m_realized.find(instance.number());
    if (found == m_realized.end()) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "layout_realizer.instance_missing",
              .message = "operation=visibility layout=unknown instance=" +
                         std::to_string(instance.number()) +
                         " source=unknown owner=unknown plane=unknown: realization is missing"}});
    }
    auto& realized = found->second;
    if (!m_backend.set_visible(realized.document_id, visible)) {
        const LayoutRealizationSource source = realized.desired.source;
        return core::Result<void, core::Diagnostics>::failure(
            {diagnostic("layout_realizer.visibility_failed", "visibility", &realized.desired,
                        &source, "RuntimeUI rejected Layout visibility")});
    }
    realized.desired.mounted.policy.visibility =
        visible ? core::LayoutVisibility::Visible : core::LayoutVisibility::Hidden;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
LayoutRealizer::set_opacity(core::MountedLayoutInstanceId instance, float opacity)
{
    const auto found = m_realized.find(instance.number());
    if (found == m_realized.end()) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "layout_realizer.instance_missing",
              .message =
                  "operation=opacity layout=unknown instance=" + std::to_string(instance.number()) +
                  " source=unknown owner=unknown plane=unknown: realization is missing"}});
    }
    auto& realized = found->second;
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    if (!m_backend.set_opacity(realized.document_id, opacity)) {
        const LayoutRealizationSource source = realized.desired.source;
        return core::Result<void, core::Diagnostics>::failure(
            {diagnostic("layout_realizer.opacity_failed", "opacity", &realized.desired, &source,
                        "RuntimeUI rejected Layout opacity")});
    }
    realized.opacity = opacity;
    return core::Result<void, core::Diagnostics>::success();
}

std::optional<std::string> LayoutRealizer::document_id(core::MountedLayoutInstanceId instance) const
{
    const auto found = m_realized.find(instance.number());
    return found == m_realized.end() ? std::nullopt
                                     : std::optional<std::string>(found->second.document_id);
}

std::optional<std::string>
LayoutRealizer::candidate_document_id(core::MountedLayoutInstanceId instance) const
{
    const auto found = m_admission_documents.find(instance.number());
    return found == m_admission_documents.end() ? std::nullopt
                                                : std::optional<std::string>(found->second);
}

std::optional<std::string>
LayoutRealizer::document_id(const core::ScopedLayoutInstanceId& semantic_instance) const
{
    std::optional<std::string> result;
    for (const auto& [_, realized] : m_realized) {
        if (!realized.desired.semantic_key)
            continue;
        const auto* scoped =
            std::get_if<core::ScopedLayoutMountKey>(&*realized.desired.semantic_key);
        if (!scoped || scoped->instance != semantic_instance)
            continue;
        if (result)
            return std::nullopt;
        result = realized.document_id;
    }
    return result;
}

std::optional<std::string> LayoutRealizer::document_id(const core::LayoutId& layout) const
{
    std::optional<std::string> result;
    for (const auto& [_, realized] : m_realized) {
        if (realized.desired.mounted.layout != layout)
            continue;
        if (result)
            return std::nullopt;
        result = realized.document_id;
    }
    return result;
}

core::Result<void, core::Diagnostics>
LayoutRealizer::reconcile(std::vector<RuntimeMountedLayout> desired, bool recreate,
                          const presentation::LayoutPublicationAdmission& admit)
{
    auto session = require_session(desired.empty() ? nullptr : &desired.front(), "reconcile");
    if (!session)
        return session;
    // Dialogue-owned documents shadow the shell's default role only while visible.
    // Keep the manager's requested policy intact so the fallback returns on exit.
    const auto dialogue_role = core::compiled::SystemLayoutRole::Dialogue;
    const auto is_dialogue_override = [dialogue_role](const RuntimeMountedLayout& item) {
        return item.system_role == dialogue_role && item.semantic_owner &&
               std::holds_alternative<core::DialoguePresentationOwner>(*item.semantic_owner);
    };
    const bool has_visible_override = std::ranges::any_of(desired, [&](const auto& item) {
        return is_dialogue_override(item) &&
               item.mounted.policy.visibility == core::LayoutVisibility::Visible;
    });
    std::unordered_map<std::uint64_t, RuntimeMountedLayout> shadowed_requests;
    for (auto& item : desired) {
        if (item.system_role != dialogue_role)
            continue;
        if (is_dialogue_override(item)) {
            if (item.mounted.policy.visibility != core::LayoutVisibility::Visible) {
                shadowed_requests.emplace(item.mounted.instance.number(), item);
                item.system_role.reset();
            }
        } else if (has_visible_override) {
            shadowed_requests.emplace(item.mounted.instance.number(), item);
            item.mounted.policy.visibility = core::LayoutVisibility::Hidden;
            item.mounted.policy.input = core::LayoutInputMode::None;
            item.system_role.reset();
        }
    }
    std::sort(desired.begin(), desired.end(), ordered_before);

    std::unordered_set<std::uint64_t> instances;
    std::unordered_set<std::string> builtin_ids;
    std::unordered_set<std::uint8_t> system_roles;
    std::vector<CandidateLayout> candidates;
    candidates.reserve(desired.size());
    for (const auto& item : desired) {
        if (!instances.insert(item.mounted.instance.number()).second) {
            const LayoutRealizationSource source = item.source;
            return core::Result<void, core::Diagnostics>::failure(
                {diagnostic("layout_realizer.instance_conflict", "validate", &item, &source,
                            "duplicate mounted instance identity")});
        }
        if (item.system_role &&
            !system_roles.insert(static_cast<std::uint8_t>(*item.system_role)).second) {
            const LayoutRealizationSource source = item.source;
            return core::Result<void, core::Diagnostics>::failure(
                {diagnostic("layout_realizer.system_role_conflict", "validate", &item, &source,
                            "multiple mounted Layouts claim the same system role")});
        }
        auto prepared = prepare_source(item);
        if (!prepared)
            return core::Result<void, core::Diagnostics>::failure(std::move(prepared).error());
        PreparedSource prepared_value = std::move(*prepared.value_if());
        auto scale_policy = resolve_scale_policy(item);
        if (!scale_policy)
            return core::Result<void, core::Diagnostics>::failure(std::move(scale_policy).error());

        std::vector<assets::AssetLease<assets::FontAsset>> font_leases;
        if (m_require_resident_font_leases && m_project) {
            if (const auto* layout = m_project->find_layout(item.mounted.layout)) {
                font_leases.reserve(layout->dependencies.fonts.size());
                for (const auto& font : layout->dependencies.fonts) {
                    const assets::FontAssetRequest request{.alias = font.text(),
                                                           .source_path = std::nullopt,
                                                           .style = TextFontRegular};
                    const auto* lease = m_assets.leased_font_on_owner(request);
                    if (lease == nullptr) {
                        const LayoutRealizationSource source = item.source;
                        return core::Result<void, core::Diagnostics>::failure({diagnostic(
                            "layout_realizer.font_lease_missing", "validate", &item, &source,
                            "mandatory Layout font dependency is not resident: " + font.text())});
                    }
                    lease->mark_used_on_owner();
                    font_leases.push_back(*lease);
                }
            }
        }

        const auto old = m_realized.find(item.mounted.instance.number());
        const bool content_same = old != m_realized.end() &&
                                  old->second.desired.mounted.layout == item.mounted.layout &&
                                  old->second.desired.source == item.source;
        if (prepared_value.kind == PreparedSource::Kind::Builtin &&
            !builtin_ids.insert(builtin_document_id(prepared_value.builtin)).second) {
            return core::Result<void, core::Diagnostics>::failure(
                {diagnostic("layout_realizer.document_conflict", "validate", &item, &item.source,
                            "desired Layouts resolve to the same built-in document")});
        }
        auto shadowed = shadowed_requests.find(item.mounted.instance.number());
        candidates.push_back(
            {.realized = {.desired = item,
                          .document_id = content_same ? old->second.document_id : std::string{},
                          .realization_version =
                              old == m_realized.end() ? 1 : old->second.realization_version,
                          .opacity = old == m_realized.end() ? 1.0f : old->second.opacity,
                          .scale_policy = std::move(*scale_policy.value_if()),
                          .composition_group = layout_composition_group(item.composition_group),
                          .font_leases = std::move(font_leases),
                          .shadowed_request = shadowed == shadowed_requests.end()
                                                  ? std::nullopt
                                                  : std::optional<RuntimeMountedLayout>{std::move(
                                                        shadowed->second)}},
             .prepared = std::move(prepared_value),
             .load_required = recreate || !content_same});
    }

    struct ContextCompatibility {
        core::PresentationPlane plane = core::PresentationPlane::GameUi;
        core::PresentationCompositionGroup composition_group =
            core::PresentationCompositionGroup::Interface;
        core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
        core::LayoutInputMode input = core::LayoutInputMode::Normal;
        core::MountedLayoutOwner owner = core::MountedLayoutOwner::Gameplay;
        core::LayoutScalePolicy scale_policy{};
        bool operator==(const ContextCompatibility&) const = default;
    };
    std::optional<ContextCompatibility> previous_compatibility;
    bool previous_isolated_mount = false;
    LayoutContextCompatibilityGroup compatibility_group = 0;
    // Existing and staged panel documents can coexist throughout admission.
    // Keep their producer slots disjoint until the transaction commits.
    std::bitset<layout_surface_producer_capacity> panel_slots;
    if (m_layout_surface_slot_reserved)
        for (std::uint16_t slot = 0; slot < layout_surface_producer_capacity; ++slot)
            if (m_layout_surface_slot_reserved(slot))
                panel_slots.set(slot);
    for (const auto& [_, realized] : m_realized) {
        if (realized.desired.composition_group == core::PresentationCompositionGroup::LayoutSurface)
            panel_slots.set(realized.compatibility_group);
    }
    for (auto& candidate : candidates) {
        const auto& desired_layout = candidate.realized.desired;
        const auto& mounted = desired_layout.mounted;
        if (desired_layout.composition_group == core::PresentationCompositionGroup::LayoutSurface) {
            const auto existing = m_realized.find(mounted.instance.number());
            if (existing != m_realized.end() &&
                existing->second.desired.composition_group ==
                    core::PresentationCompositionGroup::LayoutSurface &&
                !candidate.load_required &&
                existing->second.desired.mounted.policy.plane == mounted.policy.plane &&
                existing->second.desired.mounted.policy.clock == mounted.policy.clock &&
                existing->second.desired.mounted.policy.input == mounted.policy.input &&
                existing->second.desired.mounted.owner == mounted.owner &&
                existing->second.scale_policy == candidate.realized.scale_policy &&
                existing->second.desired.surface_size == desired_layout.surface_size) {
                candidate.realized.compatibility_group = existing->second.compatibility_group;
            } else {
                std::size_t slot = 0;
                while (slot < panel_slots.size() && panel_slots.test(slot))
                    ++slot;
                if (slot == panel_slots.size())
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "stage.layout_surface_pass_capacity",
                          .message = "LayoutSurface producer reservations are exhausted"}});
                panel_slots.set(slot);
                candidate.realized.compatibility_group =
                    static_cast<LayoutContextCompatibilityGroup>(slot);
            }
            continue;
        }
        if (desired_layout.activity_bounds) {
            // Count overlays down from the top. In sequence, one would renumber every Layout drawn
            // above it, and a renumbered document is rebuilt without its local state.
            auto group = std::numeric_limits<LayoutContextCompatibilityGroup>::max();
            if (const auto existing = m_realized.find(mounted.instance.number());
                existing != m_realized.end())
                group = existing->second.compatibility_group;
            else
                while (std::ranges::any_of(m_realized, [&](const auto& entry) {
                    return entry.second.compatibility_group == group;
                }))
                    --group;
            candidate.realized.compatibility_group = group;
            continue;
        }
        const ContextCompatibility compatibility{
            .plane = mounted.policy.plane,
            .composition_group = desired_layout.composition_group,
            .clock = mounted.policy.clock,
            .input = mounted.policy.input,
            .owner = mounted.owner,
            .scale_policy = candidate.realized.scale_policy,
        };
        const bool isolated_mount = desired_layout.semantic_owner.has_value();
        if (previous_compatibility &&
            (*previous_compatibility != compatibility || previous_isolated_mount || isolated_mount))
            ++compatibility_group;
        candidate.realized.compatibility_group = compatibility_group;
        previous_compatibility = compatibility;
        previous_isolated_mount = isolated_mount;
    }

    std::vector<std::string> next_order;
    for (auto& candidate : candidates) {
        auto& realized = candidate.realized;
        const auto& mounted = realized.desired.mounted;
        const auto old = m_realized.find(mounted.instance.number());
        if (old != m_realized.end()) {
            const auto& previous = old->second;
            const auto& policy = previous.desired.mounted.policy;
            candidate.load_required |=
                policy.plane != mounted.policy.plane || policy.clock != mounted.policy.clock ||
                policy.input != mounted.policy.input ||
                previous.desired.mounted.owner != mounted.owner ||
                previous.scale_policy != realized.scale_policy ||
                previous.composition_group != realized.composition_group ||
                previous.compatibility_group != realized.compatibility_group ||
                !m_backend.document_exists(previous.document_id);
            realized.realization_version += static_cast<std::uint64_t>(candidate.load_required);
        }
        if (candidate.load_required) {
            auto builtin = candidate.prepared.kind == PreparedSource::Kind::Builtin
                               ? builtin_document_id(candidate.prepared.builtin)
                               : std::string{};
            realized.document_id =
                !builtin.empty() && !m_backend.document_exists(builtin)
                    ? std::move(builtin)
                    : generated_document_id(realized.desired, realized.realization_version);
        }
        next_order.push_back(realized.document_id);
    }

    const std::unordered_set<std::string> next_documents(next_order.begin(), next_order.end());
    std::vector<const RealizedLayout*> obsolete;
    for (const auto& [_, previous] : m_realized)
        if (!next_documents.contains(previous.document_id) &&
            m_backend.document_exists(previous.document_id))
            obsolete.push_back(&previous);
    std::ranges::sort(obsolete, [](const auto* lhs, const auto* rhs) {
        return ordered_before(lhs->desired, rhs->desired);
    });
    std::vector<std::string> retired;
    for (const auto* previous : obsolete)
        retired.push_back(previous->document_id);

    std::vector<std::string> staged;
    const auto discard_staged = [&]() {
        for (auto it = staged.rbegin(); it != staged.rend(); ++it)
            (void)m_backend.unload(*it);
    };
    for (const auto& candidate : candidates) {
        if (!candidate.load_required)
            continue;
        const auto& realized = candidate.realized;
        if (!load_candidate(candidate)) {
            discard_staged();
            return core::Result<void, core::Diagnostics>::failure({diagnostic(
                "layout_realizer.create_failed", "create", &realized.desired,
                &realized.desired.source, "RuntimeUI failed to load validated Layout source")});
        }
        staged.push_back(realized.document_id);
        if (!m_backend.set_opacity(realized.document_id, realized.opacity)) {
            discard_staged();
            return core::Result<void, core::Diagnostics>::failure(
                {diagnostic("layout_realizer.opacity_failed", "opacity", &realized.desired,
                            &realized.desired.source, "RuntimeUI rejected Layout opacity")});
        }
    }

    auto prepared = m_backend.prepare_publication(next_order, retired);
    if (!prepared) {
        discard_staged();
        return prepared;
    }
    if (admit) {
        for (const auto& candidate : candidates)
            m_admission_documents.emplace(candidate.realized.desired.mounted.instance.number(),
                                          candidate.realized.document_id);
        auto admitted = admit();
        m_admission_documents.clear();
        if (!admitted) {
            discard_staged();
            return admitted;
        }
    }

    // Admission is the last fallible step. The staged and retained documents already have
    // their final context keys. Publish metadata before Show can dispatch authored handlers.
    const auto published = [](bool success) {
        assert(success && "Prepared Layout publication invalidated during commit");
        (void)success;
    };
    for (const auto& document : retired)
        published(m_backend.unload(document));
    for (const auto& candidate : candidates) {
        const auto& realized = candidate.realized;
        published(m_backend.set_mount_context(realized.document_id, realized.desired));
        published(m_backend.apply_policy(realized.document_id, realized.desired.mounted.policy,
                                         realized.composition_group, realized.desired.mounted.owner,
                                         realized.scale_policy, realized.compatibility_group,
                                         realized.desired.surface_size));
    }
    published(m_backend.apply_order(next_order));
    for (const auto& candidate : candidates) {
        const auto& realized = candidate.realized;
        m_backend.set_modal_suppression(realized.document_id, realized.desired.modal_suppression);
        published(m_backend.set_visible(realized.document_id,
                                        realized.desired.mounted.policy.visibility ==
                                            core::LayoutVisibility::Visible));
    }

    RealizedMap next;
    next.reserve(candidates.size());
    for (auto& candidate : candidates) {
        next.emplace(candidate.realized.desired.mounted.instance.number(),
                     std::move(candidate.realized));
    }
    m_realized = std::move(next);
    publish_system_layout_documents(m_realized);
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<LayoutRealizer::PreparedSource, core::Diagnostics>
LayoutRealizer::prepare_source(const RuntimeMountedLayout& desired) const
{
    return std::visit(
        [this, &desired](const auto& source) -> core::Result<PreparedSource, core::Diagnostics> {
            using T = std::decay_t<decltype(source)>;
            if constexpr (std::is_same_v<T, ProjectLayoutRealizationSource>) {
                if (!m_project) {
                    const LayoutRealizationSource typed_source = source;
                    return core::Result<PreparedSource, core::Diagnostics>::failure(
                        {diagnostic("layout_realizer.project_unbound", "prepare", &desired,
                                    &typed_source, "immutable Layout project is not bound")});
                }
                const auto* definition = m_project->find_layout(desired.mounted.layout);
                if (!definition) {
                    const LayoutRealizationSource typed_source = source;
                    return core::Result<PreparedSource, core::Diagnostics>::failure(
                        {diagnostic("layout_realizer.layout_missing", "prepare", &desired,
                                    &typed_source, "immutable Layout resource is missing")});
                }
                auto rml = layout_source_text(definition->rml, desired, "prepare-rml");
                auto rcss = layout_source_text(definition->rcss, desired, "prepare-rcss");
                auto lua = layout_source_text(definition->lua, desired, "prepare-lua");
                if (!rml)
                    return core::Result<PreparedSource, core::Diagnostics>::failure(
                        std::move(rml).error());
                if (!rcss)
                    return core::Result<PreparedSource, core::Diagnostics>::failure(
                        std::move(rcss).error());
                if (!lua)
                    return core::Result<PreparedSource, core::Diagnostics>::failure(
                        std::move(lua).error());

                const std::string additions =
                    "<style>" + *rcss.value_if() + "</style>" +
                    (definition->script_enabled ? "<script>" + *lua.value_if() + "</script>"
                                                : std::string{});
                std::string document;
                std::string source_url = "project:/__noveltea_inline_layout_" +
                                         sanitize_identifier(desired.mounted.layout.text()) +
                                         ".rml";
                if (const auto* rml_asset =
                        std::get_if<core::compiled::AssetLayoutSource>(&definition->rml)) {
                    if (const auto* asset = m_project->find_asset(rml_asset->asset))
                        source_url = "project:/" + asset->path;
                }
                if (definition->kind == core::compiled::LayoutKind::Fragment) {
                    const std::string root =
                        definition->default_parent.value_or("nt-layout-fragment-root");
                    document = "<rml><head>" + additions + "</head><body><div id=\"" + root +
                               "\">" + *rml.value_if() + "</div></body></rml>";
                } else {
                    document = *rml.value_if();
                    const auto head_end = document.find("</head>");
                    if (head_end == std::string::npos) {
                        const LayoutRealizationSource typed_source = source;
                        return core::Result<PreparedSource, core::Diagnostics>::failure({diagnostic(
                            "layout_realizer.document_head_missing", "prepare", &desired,
                            &typed_source, "document Layout requires a head element")});
                    }
                    document.insert(head_end, additions);
                }
                return core::Result<PreparedSource, core::Diagnostics>::success(
                    {.kind = PreparedSource::Kind::Memory,
                     .builtin = RuntimeLayoutBuiltinDocument::None,
                     .logical_path = {},
                     .source_url = std::move(source_url),
                     .rml = std::move(document)});
            } else if constexpr (std::is_same_v<T, BuiltinLayoutRealizationSource>) {
                if (source.document == RuntimeLayoutBuiltinDocument::None ||
                    builtin_document_id(source.document).empty()) {
                    const LayoutRealizationSource typed_source = source;
                    return core::Result<PreparedSource, core::Diagnostics>::failure(
                        {diagnostic("layout_realizer.builtin_invalid", "prepare", &desired,
                                    &typed_source, "shell built-in descriptor is invalid")});
                }
                return core::Result<PreparedSource, core::Diagnostics>::success(
                    {.kind = PreparedSource::Kind::Builtin,
                     .builtin = source.document,
                     .logical_path = {},
                     .source_url = {},
                     .rml = {}});
            } else if constexpr (std::is_same_v<T, AssetLayoutRealizationSource>) {
                if (source.logical_path.empty() || !m_assets.exists(source.logical_path)) {
                    const LayoutRealizationSource typed_source = source;
                    return core::Result<PreparedSource, core::Diagnostics>::failure({diagnostic(
                        "layout_realizer.asset_unreadable", "prepare", &desired, &typed_source,
                        "logical Layout asset path cannot be resolved")});
                }
                return core::Result<PreparedSource, core::Diagnostics>::success(
                    {.kind = PreparedSource::Kind::Path,
                     .builtin = RuntimeLayoutBuiltinDocument::None,
                     .logical_path = source.logical_path,
                     .source_url = source.logical_path,
                     .rml = {}});
            } else if constexpr (std::is_same_v<T, FragmentLayoutRealizationSource>) {
                if (source.fragment_rml.empty() || source.host_rml.empty()) {
                    const LayoutRealizationSource typed_source = source;
                    return core::Result<PreparedSource, core::Diagnostics>::failure({diagnostic(
                        "layout_realizer.fragment_invalid", "prepare", &desired, &typed_source,
                        "fragment source requires fragment and host RML")});
                }
                std::string document = source.host_rml;
                constexpr std::string_view marker = "__NT_LAYOUT_FRAGMENT__";
                if (document.find(marker) == std::string::npos) {
                    const LayoutRealizationSource typed_source = source;
                    return core::Result<PreparedSource, core::Diagnostics>::failure({diagnostic(
                        "layout_realizer.fragment_marker_missing", "prepare", &desired,
                        &typed_source, "fragment host is missing __NT_LAYOUT_FRAGMENT__")});
                }
                replace_all(document, marker, source.fragment_rml);
                return core::Result<PreparedSource, core::Diagnostics>::success(
                    {.kind = PreparedSource::Kind::Memory,
                     .builtin = RuntimeLayoutBuiltinDocument::None,
                     .logical_path = {},
                     .source_url = source.source_url,
                     .rml = std::move(document)});
            } else {
                if (source.rml.empty()) {
                    const LayoutRealizationSource typed_source = source;
                    return core::Result<PreparedSource, core::Diagnostics>::failure(
                        {diagnostic("layout_realizer.memory_empty", "prepare", &desired,
                                    &typed_source, "memory Layout source is empty")});
                }
                return core::Result<PreparedSource, core::Diagnostics>::success(
                    {.kind = PreparedSource::Kind::Memory,
                     .builtin = RuntimeLayoutBuiltinDocument::None,
                     .logical_path = {},
                     .source_url = source.source_url,
                     .rml = source.rml});
            }
        },
        desired.source);
}

core::Result<core::LayoutScalePolicy, core::Diagnostics>
LayoutRealizer::resolve_scale_policy(const RuntimeMountedLayout& desired) const
{
    core::LayoutScalePolicy policy;
    if (std::holds_alternative<ProjectLayoutRealizationSource>(desired.source)) {
        if (!m_project) {
            const LayoutRealizationSource source = desired.source;
            return core::Result<core::LayoutScalePolicy, core::Diagnostics>::failure(
                {diagnostic("layout_realizer.project_unbound", "resolve-scale", &desired, &source,
                            "immutable Layout project is not bound")});
        }
        const auto* definition = m_project->find_layout(desired.mounted.layout);
        if (!definition) {
            const LayoutRealizationSource source = desired.source;
            return core::Result<core::LayoutScalePolicy, core::Diagnostics>::failure(
                {diagnostic("layout_realizer.layout_missing", "resolve-scale", &desired, &source,
                            "immutable Layout resource is missing")});
        }
        policy = definition->scale_policy;
    } else if (desired.mounted.policy.plane == core::PresentationPlane::WorldOverlay) {
        policy.ui = core::LayoutScaleInheritance::Ignore;
        policy.text = core::LayoutScaleInheritance::Inherit;
    }
    return core::Result<core::LayoutScalePolicy, core::Diagnostics>::success(
        core::apply_layout_scale_overrides(policy, desired.mounted.scale_overrides));
}

core::Result<std::string, core::Diagnostics>
LayoutRealizer::layout_source_text(const core::compiled::LayoutSource& source,
                                   const RuntimeMountedLayout& desired, const char* operation) const
{
    if (const auto* inline_source = std::get_if<core::compiled::InlineLayoutSource>(&source))
        return core::Result<std::string, core::Diagnostics>::success(inline_source->text);
    if (!m_project) {
        const LayoutRealizationSource typed_source = desired.source;
        return core::Result<std::string, core::Diagnostics>::failure(
            {diagnostic("layout_realizer.project_unbound", operation, &desired, &typed_source,
                        "immutable Layout project is not bound")});
    }
    const auto& asset_id = std::get<core::compiled::AssetLayoutSource>(source).asset;
    const auto* asset = m_project->find_asset(asset_id);
    if (!asset) {
        const LayoutRealizationSource typed_source = desired.source;
        return core::Result<std::string, core::Diagnostics>::failure(
            {diagnostic("layout_realizer.source_asset_missing", operation, &desired, &typed_source,
                        "Layout source asset is missing: " + asset_id.text())});
    }
    const std::string logical_path = "project:/" + asset->path;
    auto text = m_assets.read_text(logical_path);
    if (!text) {
        const LayoutRealizationSource typed_source =
            AssetLayoutRealizationSource{.logical_path = logical_path};
        return core::Result<std::string, core::Diagnostics>::failure(
            {diagnostic("layout_realizer.source_unreadable", operation, &desired, &typed_source,
                        text.error.message)});
    }
    return core::Result<std::string, core::Diagnostics>::success(std::move(*text.value));
}

bool LayoutRealizer::load_candidate(const CandidateLayout& candidate)
{
    const auto& realized = candidate.realized;
    if (m_backend.document_exists(realized.document_id))
        return false;
    auto staging_policy = realized.desired.mounted.policy;
    staging_policy.visibility = core::LayoutVisibility::Hidden;

    if (!m_backend.set_mount_context(realized.document_id, realized.desired,
                                     realized.desired.composition_group !=
                                         core::PresentationCompositionGroup::LayoutSurface))
        return false;

    if (std::holds_alternative<ProjectLayoutRealizationSource>(realized.desired.source) &&
        m_project) {
        std::vector<std::string> cursor_image_dependencies;
        if (const auto* definition = m_project->find_layout(realized.desired.mounted.layout)) {
            cursor_image_dependencies.reserve(definition->dependencies.images.size());
            for (const auto& asset_id : definition->dependencies.images) {
                if (const auto* asset = m_project->find_asset(asset_id))
                    cursor_image_dependencies.push_back("project:/" + asset->path);
            }
        }
        m_backend.set_cursor_image_dependencies(realized.document_id,
                                                std::move(cursor_image_dependencies));
    }

    const auto group = layout_composition_group(realized.desired.composition_group);
    bool loaded = false;
    switch (candidate.prepared.kind) {
    case PreparedSource::Kind::Builtin:
        loaded =
            m_backend.load_builtin(realized.document_id, candidate.prepared.builtin, staging_policy,
                                   group, realized.desired.mounted.owner, realized.scale_policy,
                                   realized.compatibility_group, realized.desired.surface_size);
        break;
    case PreparedSource::Kind::Path:
        loaded = m_backend.load_path(realized.document_id, candidate.prepared.logical_path,
                                     staging_policy, group, realized.desired.mounted.owner,
                                     realized.scale_policy, realized.compatibility_group,
                                     realized.desired.surface_size);
        break;
    case PreparedSource::Kind::Memory:
        loaded = m_backend.load_memory(realized.document_id, candidate.prepared.rml,
                                       candidate.prepared.source_url, staging_policy, group,
                                       realized.desired.mounted.owner, realized.scale_policy,
                                       realized.compatibility_group, realized.desired.surface_size);
        break;
    }
    if (!loaded) {
        m_backend.clear_mount_context(realized.document_id);
        return false;
    }
    if (!m_backend.set_mount_context(realized.document_id, realized.desired,
                                     realized.desired.composition_group !=
                                         core::PresentationCompositionGroup::LayoutSurface)) {
        (void)m_backend.unload(realized.document_id);
        m_backend.clear_mount_context(realized.document_id);
        return false;
    }
    return true;
}

void LayoutRealizer::publish_system_layout_documents(const RealizedMap& realized)
{
    std::vector<presentation::RuntimeSystemLayoutDocumentBinding> bindings;
    bindings.reserve(realized.size());
    for (const auto& [_, item] : realized) {
        if (item.desired.system_role) {
            bindings.push_back(
                {.role = *item.desired.system_role, .document_id = item.document_id});
        }
    }
    std::sort(bindings.begin(), bindings.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.role < rhs.role; });
    m_backend.set_system_layout_documents(bindings);
}

core::Result<void, core::Diagnostics>
LayoutRealizer::require_session(const RuntimeMountedLayout* desired, const char* operation) const
{
    if (m_project && m_host_generation)
        return core::Result<void, core::Diagnostics>::success();
    const LayoutRealizationSource* source = desired ? &desired->source : nullptr;
    return core::Result<void, core::Diagnostics>::failure(
        {diagnostic("layout_realizer.session_unbound", operation, desired, source,
                    "Layout realization requires a bound project session")});
}

LayoutRealizationResult
LayoutRealizer::stale_result(HostGeneration requested,
                             std::optional<core::MountedLayoutInstanceId> instance,
                             const RuntimeMountedLayout* desired, const char* operation) const
{
    LayoutRealizationResult result;
    result.disposition = LayoutRealizationDisposition::RejectedStale;
    result.instance = instance;
    const LayoutRealizationSource* source = desired ? &desired->source : nullptr;
    result.diagnostics.push_back(
        diagnostic("layout_realizer.stale_session_generation", operation, desired, source,
                   "request generation " + std::to_string(requested.number()) +
                       " does not match active generation " +
                       (m_host_generation ? std::to_string(m_host_generation->number())
                                          : std::string("none"))));
    return result;
}

core::Diagnostic LayoutRealizer::diagnostic(std::string code, const char* operation,
                                            const RuntimeMountedLayout* desired,
                                            const LayoutRealizationSource* source,
                                            std::string message) const
{
    std::string context = "operation=" + std::string(operation) + " layout=";
    context += desired ? desired->mounted.layout.text() : "unknown";
    context += " instance=";
    context += desired ? std::to_string(desired->mounted.instance.number()) : "unknown";
    context += " source=";
    context += source ? source_name(*source) : "unknown";
    context += " owner=";
    context += desired ? owner_name(desired->mounted.owner) : "unknown";
    context += " plane=";
    context += desired ? plane_name(desired->mounted.policy.plane) : "unknown";
    context += ": " + std::move(message);
    return {.code = std::move(code),
            .message = std::move(context),
            .source_path = source ? source_path(*source) : std::string{}};
}

std::string LayoutRealizer::builtin_document_id(RuntimeLayoutBuiltinDocument document)
{
    switch (document) {
    case RuntimeLayoutBuiltinDocument::Title:
        return "runtime_title";
    case RuntimeLayoutBuiltinDocument::GameHud:
        return "runtime_game";
    case RuntimeLayoutBuiltinDocument::PauseMenu:
        return "runtime_pause_menu";
    case RuntimeLayoutBuiltinDocument::SaveMenu:
        return "runtime_save_menu";
    case RuntimeLayoutBuiltinDocument::LoadMenu:
        return "runtime_load_menu";
    case RuntimeLayoutBuiltinDocument::SettingsMenu:
        return "runtime_settings_menu";
    case RuntimeLayoutBuiltinDocument::TextLog:
        return "runtime_text_log";
    case RuntimeLayoutBuiltinDocument::Modal:
        return "runtime_modal";
    case RuntimeLayoutBuiltinDocument::CommandBuilder:
        return "runtime_command_builder";
    case RuntimeLayoutBuiltinDocument::SceneText:
        return "runtime_scene_text";
    case RuntimeLayoutBuiltinDocument::SceneChoice:
        return "runtime_scene_choice";
    case RuntimeLayoutBuiltinDocument::Dialogue:
        return "runtime_dialogue";
    case RuntimeLayoutBuiltinDocument::Licenses:
        return "runtime_licenses";
    case RuntimeLayoutBuiltinDocument::Inventory:
        return "runtime_inventory";
    case RuntimeLayoutBuiltinDocument::VerbMenu:
        return "runtime_verb_menu";
    case RuntimeLayoutBuiltinDocument::None:
        return {};
    }
    return {};
}

std::string LayoutRealizer::generated_document_id(const RuntimeMountedLayout& desired,
                                                  std::uint64_t version)
{
    return "layout_" + sanitize_identifier(desired.mounted.layout.text()) + "_instance_" +
           std::to_string(desired.mounted.instance.number()) + "_realization_" +
           std::to_string(version);
}

bool LayoutRealizer::ordered_before(const RuntimeMountedLayout& lhs,
                                    const RuntimeMountedLayout& rhs) noexcept
{
    if (lhs.mounted.policy.plane != rhs.mounted.policy.plane)
        return lhs.mounted.policy.plane < rhs.mounted.policy.plane;
    if (lhs.mounted.policy.local_order != rhs.mounted.policy.local_order)
        return lhs.mounted.policy.local_order < rhs.mounted.policy.local_order;
    return lhs.mounted.instance < rhs.mounted.instance;
}

} // namespace noveltea::host
