#pragma once

#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/presentation/runtime_layout_manager.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace noveltea {

class StagePresentationBackend;
struct RealizedStageFrame;
struct StageSurfacePass;
class PresentationTransitionBackend;

namespace core {
class CompiledProject;
}

namespace host {

class LayoutRealizer;

class PresentationLayoutReconciler final {
public:
    PresentationLayoutReconciler(presentation::RuntimeLayoutManager& layouts,
                                 LayoutRealizer& realizer) noexcept;
    ~PresentationLayoutReconciler() = default;

    PresentationLayoutReconciler(const PresentationLayoutReconciler&) = delete;
    PresentationLayoutReconciler& operator=(const PresentationLayoutReconciler&) = delete;
    PresentationLayoutReconciler(PresentationLayoutReconciler&&) = delete;
    PresentationLayoutReconciler& operator=(PresentationLayoutReconciler&&) = delete;

    void bind_project(const core::CompiledProject& project) noexcept;
    void replace_runtime_session() noexcept;
    void clear_session() noexcept;

    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile(const core::RuntimePresentationSnapshot& snapshot,
              const presentation::LayoutPublicationAdmission& admit = {},
              const RealizedStageFrame* stage = nullptr,
              const std::function<core::Result<void, core::Diagnostics>(
                  const StageSurfacePass&, const std::string&)>& admit_surface = {});
    [[nodiscard]] std::optional<std::string>
    surface_document(core::PresentationSnapshotRevision revision,
                     core::StageOccurrenceId node) const;
    // Whether the current revision still shows this panel document.
    [[nodiscard]] bool current_surface_document(const std::string& document) const;
    struct ActiveFeedBinding {
        std::string document_id;
        std::optional<core::LayoutMountOccurrenceId> layout_occurrence;
        std::string port;
        core::StageMountKey mount;
        core::RenderSurfaceId surface;
    };
    [[nodiscard]] bool has_feed_bindings() const noexcept;
    [[nodiscard]] std::vector<ActiveFeedBinding> active_feed_bindings() const;
    void apply_transition_state(const PresentationTransitionBackend& transitions,
                                StagePresentationBackend& world);

    [[nodiscard]] std::optional<core::PresentationSnapshotRevision>
    current_revision() const noexcept
    {
        return m_current_revision;
    }

private:
    struct MountedPresentationLayout {
        std::optional<core::MountedLayoutPresentationKey> key;
        core::MountedLayoutInstanceId instance;
        core::LayoutId layout;
        std::optional<core::PresentationOwner> semantic_owner;
        core::MountedLayoutOwner owner = core::MountedLayoutOwner::Gameplay;
        core::MountedLayoutPolicy policy;
        core::LayoutScaleOverrides scale_overrides{};
        std::optional<core::LayoutMountOccurrenceId> occurrence;
        std::vector<core::LayoutResolvedInput> inputs;
        std::vector<core::LayoutSignalId> connected_signals;
        std::optional<core::LayoutStateShape> state_shape;
        std::vector<core::PresentationLayoutStateValue> state_values;
        std::vector<core::PresentationMaterialParameter> material_parameters;
        std::vector<core::PresentationMaterialTextureBinding> material_textures;
        std::optional<double> material_camera_zoom;
        std::optional<core::TriggerContext> trigger_context;
        core::PresentationCompositionGroup composition_group =
            core::PresentationCompositionGroup::Interface;
        core::PresentationSnapshotRevision revision =
            core::PresentationSnapshotRevision::from_number(0);
        std::optional<core::PresentationLayoutRoomGeometry> room_geometry;
        std::optional<core::StageOccurrenceId> surface_node = std::nullopt;
        core::LayoutSurfaceSize surface_size{};
        // Set when a panel document has served every revision from this one to `revision`.
        std::optional<core::PresentationSnapshotRevision> first_revision = std::nullopt;
        std::optional<core::PersistableValue> hud_defaults = std::nullopt;
        std::optional<core::compiled::NormalizedRect> activity_bounds = std::nullopt;
        std::vector<core::LayoutFeedBinding> feed_bindings = {};

        [[nodiscard]] bool serves(core::PresentationSnapshotRevision value) const noexcept
        {
            return value.number() >= first_revision.value_or(revision).number() &&
                   value.number() <= revision.number();
        }
    };

    void release_retained(const PresentationTransitionBackend& transitions,
                          StagePresentationBackend& world);

    presentation::RuntimeLayoutManager& m_layouts;
    LayoutRealizer& m_realizer;
    const core::CompiledProject* m_project = nullptr;
    std::unordered_map<std::string, MountedPresentationLayout> m_current;
    std::unordered_map<std::uint64_t, std::vector<MountedPresentationLayout>> m_retained;
    std::optional<core::PresentationSnapshotRevision> m_current_revision;
};

} // namespace host
} // namespace noveltea
