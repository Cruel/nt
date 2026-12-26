#pragma once
#ifndef NOVELTEA_CORE_FEATURE_CONTRACT_GRAPH_HPP
#define NOVELTEA_CORE_FEATURE_CONTRACT_GRAPH_HPP

#include "noveltea/core/spatial_stage.hpp"

#include <span>
#include <string_view>

namespace noveltea::core {

using FeatureDependency =
    std::variant<StageId, CompositionId, AssetId, AnimationId, MaterialId, LayoutId, MotionTrackId,
                 FontFamilyId, TextStyleId, InteractableDefinitionId, ArchetypeId>;
using FeatureResource =
    std::variant<AssetId, AnimationId, MaterialId, LayoutId, FontFamilyId, TextStyleId>;
using FeatureResources = std::map<FeatureResource, std::vector<FeatureResource>>;

// The immutable compiled catalog is the resource edge authority. A package
// adapter can supply additional Material texture edges from its shader metadata.
[[nodiscard]] FeatureResources
compiled_feature_resources(std::span<const compiled::AssetResource> assets,
                           std::span<const compiled::AnimationResource> animations,
                           std::span<const compiled::LayoutResource> layouts,
                           std::span<const compiled::MaterialInterfaceResource> materials,
                           const compiled::Typography& typography = {});

[[nodiscard]] std::set<FeatureResource>
compiled_model_ozz_resources(std::span<const compiled::AssetResource> assets);

[[nodiscard]] std::set<FeatureResource>
compiled_model_vrm_resources(std::span<const compiled::AssetResource> assets,
                             std::span<const compiled::MaterialInterfaceResource> materials);

[[nodiscard]] std::vector<FeatureDependency>
compiled_typography_roots(const compiled::Typography& typography);

[[nodiscard]] std::vector<MotionTrackId>
collect_scene_motion_track_roots(std::span<const compiled::SceneDefinition> scenes);

inline constexpr std::string_view spatial_3d_feature = "spatial-3d";
inline constexpr std::string_view model_ozz_feature = "model-3d-ozz";
inline constexpr std::string_view model_3d_feature = "model-3d";
inline constexpr std::string_view model_vrm_feature = "model-3d-vrm";

struct FeatureClosure {
    std::set<FeatureDependency> reachable;
    std::set<FeatureResource> resources;
    std::set<std::string> required_features;
    std::set<AssetId> explicit_region_masks;
    std::set<InputRegionMaskDependency> region_highlight_masks;
};

// Only direct admitted IDs may be requested by a controller. Transitive
// dependencies in readiness are retained for realization, not API authority.
struct StageControllerAllowlist {
    std::set<FeatureDependency> admitted;
    FeatureClosure readiness;
};

struct CompositionOverrideRoot {
    CompositionId composition;
    std::string input;
    CompositionValue value;
};
[[nodiscard]] Result<std::vector<CompositionOverrideRoot>, Diagnostics>
collect_scene_composition_override_roots(const SpatialDefinitions& definitions,
                                         std::span<const compiled::SceneDefinition> scenes);

// The graph is compiled once from immutable Stage/Composition and resource declarations.
// Consumers differ by their roots, not by independent dependency walkers.
class FeatureContractGraph {
public:
    [[nodiscard]] static Result<FeatureContractGraph, Diagnostics>
    compile(const SpatialDefinitions& definitions, const FeatureResources& resources,
            std::span<const MotionTrackId> extra_motion_roots = {},
            std::span<const CompositionOverrideRoot> extra_composition_roots = {},
            const CompositionAssetKinds* assets = nullptr,
            const std::set<FeatureResource>& spatial_3d_resources = {},
            std::span<const FeatureDependency> extra_resource_roots = {},
            std::span<const compiled::InteractableDefinition> interactables = {},
            std::span<const compiled::ArchetypeDefinition> archetypes = {},
            std::span<const compiled::SceneDefinition> scenes = {},
            const compiled::Localization* localization = nullptr,
            const std::set<FeatureResource>& model_ozz_resources = {},
            std::span<const compiled::CharacterDefinition> characters = {},
            const std::set<FeatureResource>& model_vrm_resources = {});

    [[nodiscard]] const FeatureClosure& validation() const { return m_declared; }
    // Physical shader metadata is supplied by the authoring/preview adapter.
    // The graph owns the attachment dependency and deduplicates the warning.
    [[nodiscard]] Diagnostics
    shadow_caster_diagnostics(const std::set<MaterialId>& custom_vertex_materials) const;
    [[nodiscard]] const FeatureClosure& package_inclusion() const { return m_declared; }
    // The exporter adds message icon roots from its flattened selected catalogs,
    // rather than the complete authored localization catalog.
    [[nodiscard]] Result<FeatureClosure, Diagnostics>
    package_inclusion_without_message_icons() const;
    // Export may omit unreferenced catalog declarations. Structural Stage,
    // Composition and Motion Track roots (including closed input domains)
    // remain mandatory; the caller supplies the retained global roots.
    [[nodiscard]] Result<FeatureClosure, Diagnostics>
    projected_package_inclusion(std::span<const FeatureDependency> retained_roots,
                                bool include_message_icons = true) const;
    [[nodiscard]] Result<FeatureClosure, Diagnostics>
    mandatory_readiness(std::span<const StageMount> mounted) const;
    // Exact published/candidate occurrence roots, including resolved Composition overrides.
    [[nodiscard]] Result<FeatureClosure, Diagnostics>
    mounted_readiness(const StageSnapshot& snapshot) const;
    [[nodiscard]] Result<StageControllerAllowlist, Diagnostics>
    controller_allowlist(const StageSnapshot& snapshot, StageOccurrenceId owner) const;
    [[nodiscard]] Result<FeatureClosure, Diagnostics>
    mounted_residency(const StageSnapshot* candidate, const StageSnapshot* predecessor) const;
    [[nodiscard]] Result<FeatureClosure, Diagnostics>
    speculative_prefetch(std::span<const StageId> predicted) const;
    [[nodiscard]] Result<FeatureClosure, Diagnostics>
    runtime_demand(std::span<const FeatureDependency> demanded) const;
    [[nodiscard]] Result<FeatureClosure, Diagnostics>
    residency(std::span<const StageMount> current, std::span<const StageMount> candidate,
              std::span<const StageMount> predecessor) const;
    [[nodiscard]] const std::set<std::string>& required_features() const
    {
        return m_declared.required_features;
    }
    [[nodiscard]] std::set<std::string>
    missing_compiled_features(const std::set<std::string>& compiled_features) const;

private:
    struct Node {
        std::set<FeatureDependency> edges;
        std::set<AssetId> message_icon_edges;
        bool requires_spatial_3d = false;
        bool requires_model_3d = false;
        bool requires_model_ozz = false;
        bool requires_model_vrm = false;
        std::size_t direct_nodes = 0;
        std::map<CompositionId, std::size_t> composition_counts;
        std::set<AssetId> explicit_region_masks;
        std::set<InputRegionMaskDependency> region_highlight_masks;
        std::set<MaterialId> shadow_caster_materials;
    };
    std::map<FeatureDependency, Node> m_nodes;
    FeatureClosure m_declared;
    std::set<MaterialId> m_shadow_caster_materials;
    std::vector<FeatureDependency> m_package_roots;
    std::vector<FeatureDependency> m_declared_roots;
    std::map<StageId, FeatureClosure> m_effective_stages;
    std::map<CompositionId, std::set<FeatureDependency>> m_composition_signal_roots;
    std::map<CompositionId, CompositionContract> m_composition_contracts;
    std::optional<CompositionAssetKinds> m_asset_kinds;
    std::map<AnimationId, std::set<AssetId>> m_animation_mask_images;
    std::map<MessageId, std::set<AssetId>> m_text_icon_assets;

    [[nodiscard]] Result<FeatureClosure, Diagnostics>
    closure(std::span<const FeatureDependency> roots, bool include_message_icons = true) const;
    [[nodiscard]] Result<FeatureClosure, Diagnostics>
    effective_closure(std::span<const FeatureDependency> roots) const;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_FEATURE_CONTRACT_GRAPH_HPP
