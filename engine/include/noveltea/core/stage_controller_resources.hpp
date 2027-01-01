#pragma once
#ifndef NOVELTEA_CORE_STAGE_CONTROLLER_RESOURCES_HPP
#define NOVELTEA_CORE_STAGE_CONTROLLER_RESOURCES_HPP

#include "noveltea/core/feature_contract_graph.hpp"

#include <algorithm>
#include <span>

namespace noveltea::core {

// A detached preview owns a certified resource catalog, not a gameplay
// CompiledProject or SessionState. Both hosts resolve the same Controller API
// against this immutable view for the lifetime of their occurrence VM.
struct StageControllerResourceCatalog {
    std::shared_ptr<const SpatialDefinitions> definitions;
    std::vector<compiled::AssetResource> assets;
    std::vector<compiled::AnimationResource> animations;
    std::vector<compiled::LayoutResource> layouts;
    std::vector<compiled::MaterialInterfaceResource> materials;
    std::vector<compiled::ScriptResource> scripts;
    compiled::Localization localization;
    compiled::Typography typography;
    std::set<std::string> named_cursors;
    InputActionCatalog input_actions = builtin_input_actions();
    std::optional<FeatureContractGraph> graph;
};

class StageControllerResourceView {
public:
    StageControllerResourceView() = default;
    explicit StageControllerResourceView(const CompiledProject* project) : m_project(project) {}
    explicit StageControllerResourceView(const StageControllerResourceCatalog* catalog)
        : m_catalog(catalog)
    {
    }

    [[nodiscard]] explicit operator bool() const noexcept { return m_project || m_catalog; }

    [[nodiscard]] bool has_input_action(std::string_view id) const
    {
        if (m_project)
            return std::ranges::find(m_project->input_actions(), id, &InputActionDefinition::id) !=
                   m_project->input_actions().end();
        if (m_catalog)
            return std::ranges::find(m_catalog->input_actions, id, &InputActionDefinition::id) !=
                   m_catalog->input_actions.end();
        return false;
    }

    [[nodiscard]] const SpatialDefinitions* spatial() const noexcept
    {
        return m_project   ? m_project->spatial()
               : m_catalog ? m_catalog->definitions.get()
                           : nullptr;
    }

    [[nodiscard]] const FeatureContractGraph* feature_contract() const noexcept
    {
        return m_project                       ? m_project->feature_contract()
               : m_catalog && m_catalog->graph ? &*m_catalog->graph
                                               : nullptr;
    }

    [[nodiscard]] std::span<const compiled::AssetResource> assets() const noexcept
    {
        if (m_project)
            return m_project->assets();
        if (m_catalog)
            return m_catalog->assets;
        return {};
    }

    [[nodiscard]] std::span<const compiled::ScriptResource> scripts() const noexcept
    {
        if (m_project)
            return m_project->scripts();
        if (m_catalog)
            return m_catalog->scripts;
        return {};
    }

    [[nodiscard]] const compiled::Localization& localization() const noexcept
    {
        return m_project ? m_project->localization() : m_catalog->localization;
    }

    [[nodiscard]] const compiled::AssetResource* find_asset(const AssetId& id) const noexcept
    {
        if (m_project)
            return m_project->find_asset(id);
        if (!m_catalog)
            return nullptr;
        const auto it = std::ranges::find(m_catalog->assets, id, &compiled::AssetResource::id);
        return it != m_catalog->assets.end() ? &*it : nullptr;
    }

    [[nodiscard]] const compiled::MaterialInterfaceResource*
    find_material_interface(const MaterialId& id) const noexcept
    {
        if (m_project)
            return m_project->find_material_interface(id);
        if (!m_catalog)
            return nullptr;
        const auto it =
            std::ranges::find(m_catalog->materials, id, &compiled::MaterialInterfaceResource::id);
        return it != m_catalog->materials.end() ? &*it : nullptr;
    }

    // Null when the Layout is unknown or declares no HUD Channel.
    [[nodiscard]] const LayoutHudContract* hud_contract(const LayoutId& id) const noexcept
    {
        const compiled::LayoutResource* layout = nullptr;
        if (m_project) {
            layout = m_project->find_layout(id);
        } else if (m_catalog) {
            const auto it =
                std::ranges::find(m_catalog->layouts, id, &compiled::LayoutResource::id);
            layout = it != m_catalog->layouts.end() ? &*it : nullptr;
        }
        return layout && layout->contract.hud ? &*layout->contract.hud : nullptr;
    }

    [[nodiscard]] bool has_named_cursor(std::string_view name) const
    {
        if (m_project)
            return std::ranges::find(m_project->settings().cursors.named, name,
                                     &compiled::NamedCursorDefinition::id) !=
                   m_project->settings().cursors.named.end();
        return m_catalog && m_catalog->named_cursors.contains(std::string(name));
    }

private:
    const CompiledProject* m_project = nullptr;
    const StageControllerResourceCatalog* m_catalog = nullptr;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_CONTROLLER_RESOURCES_HPP
