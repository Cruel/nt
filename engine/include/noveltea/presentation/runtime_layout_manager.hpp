#pragma once
#ifndef NOVELTEA_PRESENTATION_RUNTIME_LAYOUT_MANAGER_HPP
#define NOVELTEA_PRESENTATION_RUNTIME_LAYOUT_MANAGER_HPP

#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/presentation/runtime_layout_input_policy.hpp"

#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::presentation {

enum class RuntimeLayoutBuiltinDocument : std::uint8_t {
    None,
    Title,
    GameHud,
    PauseMenu,
    SaveMenu,
    LoadMenu,
    SettingsMenu,
    TextLog,
    Modal,
    CommandBuilder,
    SceneText,
    SceneChoice,
    Dialogue,
    Licenses,
    Inventory,
    VerbMenu,
};

struct RuntimeLayoutProjectSource {
    auto operator<=>(const RuntimeLayoutProjectSource&) const = default;
};

struct RuntimeLayoutBuiltinSource {
    RuntimeLayoutBuiltinDocument document = RuntimeLayoutBuiltinDocument::None;
    auto operator<=>(const RuntimeLayoutBuiltinSource&) const = default;
};

struct RuntimeLayoutAssetSource {
    std::string logical_path;
    auto operator<=>(const RuntimeLayoutAssetSource&) const = default;
};

struct RuntimeLayoutFragmentSource {
    std::string source_url;
    std::string fragment_rml;
    std::string host_rml;
    auto operator<=>(const RuntimeLayoutFragmentSource&) const = default;
};

struct RuntimeLayoutMemorySource {
    std::string source_url;
    std::string rml;
    auto operator<=>(const RuntimeLayoutMemorySource&) const = default;
};

using RuntimeLayoutSource =
    std::variant<RuntimeLayoutProjectSource, RuntimeLayoutBuiltinSource, RuntimeLayoutAssetSource,
                 RuntimeLayoutFragmentSource, RuntimeLayoutMemorySource>;

// How a Stage Activity holds an ambient gameplay Layout. The mounted policy stays as requested,
// because realizing a different one would rebuild the document and lose its local state.
enum class LayoutModalSuppression : std::uint8_t {
    None,
    DisplayOnly,
    Hidden
};

struct RuntimeMountedLayout {
    core::MountedLayoutInstance mounted;
    RuntimeLayoutSource source = RuntimeLayoutProjectSource{};
    std::optional<core::compiled::SystemLayoutRole> system_role;
    std::optional<core::PresentationOwner> semantic_owner;
    std::optional<core::MountedLayoutPresentationKey> semantic_key;
    std::optional<core::LayoutMountOccurrenceId> occurrence;
    std::vector<core::LayoutResolvedInput> inputs;
    std::vector<core::LayoutSignalId> connected_signals;
    std::optional<core::LayoutStateShape> state_shape;
    std::vector<core::PresentationLayoutStateValue> state_values;
    std::vector<core::PresentationMaterialParameter> material_parameters;
    std::vector<core::PresentationMaterialTextureBinding> material_textures;
    double material_camera_zoom = 1.0;
    std::optional<core::TriggerContext> trigger_context;
    core::PresentationCompositionGroup composition_group =
        core::PresentationCompositionGroup::Interface;
    core::PresentationSnapshotRevision publication_revision =
        core::PresentationSnapshotRevision::from_number(0);
    std::optional<core::PresentationLayoutRoomGeometry> room_geometry;
    std::optional<core::PersistableValue> hud_values = std::nullopt;
    bool hud_connected = false;
    std::optional<core::compiled::NormalizedRect> activity_bounds = std::nullopt;
    std::vector<core::LayoutFeedPortDefinition> declared_feed_ports{};
    bool allow_camera_feeds = false;
    core::LayoutSurfaceSize surface_size{};
    LayoutModalSuppression modal_suppression = LayoutModalSuppression::None;
};

struct RuntimeSystemLayoutDocumentBinding {
    core::compiled::SystemLayoutRole role = core::compiled::SystemLayoutRole::Title;
    std::string document_id;
};

using LayoutPublicationAdmission = std::function<core::Result<void, core::Diagnostics>()>;

class RuntimeLayoutDocumentHost {
public:
    virtual ~RuntimeLayoutDocumentHost() = default;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    reconcile_layouts(const std::vector<RuntimeMountedLayout>& desired,
                      const LayoutPublicationAdmission& admit = {}) = 0;
};

struct RuntimeLayoutMountRequest {
    std::string layout_id;
    core::MountedLayoutOwner owner = core::MountedLayoutOwner::Gameplay;
    std::optional<core::PresentationOwner> semantic_owner;
    std::optional<core::MountedLayoutPresentationKey> semantic_key;
    std::optional<core::LayoutMountOccurrenceId> occurrence;
    std::vector<core::LayoutResolvedInput> inputs;
    std::vector<core::LayoutSignalId> connected_signals;
    std::optional<core::LayoutStateShape> state_shape;
    std::vector<core::PresentationLayoutStateValue> state_values;
    std::vector<core::PresentationMaterialParameter> material_parameters;
    std::vector<core::PresentationMaterialTextureBinding> material_textures;
    double material_camera_zoom = 1.0;
    std::optional<core::TriggerContext> trigger_context;
    core::MountedLayoutPolicy policy{
        .plane = core::PresentationPlane::GameUi,
        .clock = core::LayoutClockDomain::Gameplay,
        .input = core::LayoutInputMode::Normal,
        .gameplay_pause = core::GameplayPausePolicy::Continue,
        .visibility = core::LayoutVisibility::Visible,
        .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
        .entrance_operation = std::nullopt,
        .exit_operation = std::nullopt,
    };
    core::LayoutScaleOverrides scale_overrides{};
    RuntimeLayoutSource source = RuntimeLayoutProjectSource{};
    std::optional<core::compiled::SystemLayoutRole> system_role;
    core::PresentationCompositionGroup composition_group =
        core::PresentationCompositionGroup::Interface;
    core::PresentationSnapshotRevision publication_revision =
        core::PresentationSnapshotRevision::from_number(0);
    std::optional<core::PresentationLayoutRoomGeometry> room_geometry;
    std::optional<core::PersistableValue> hud_values = std::nullopt;
    std::optional<core::compiled::NormalizedRect> activity_bounds = std::nullopt;
    core::LayoutSurfaceSize surface_size{};
};

class RuntimeLayoutManager {
public:
    explicit RuntimeLayoutManager(
        std::uint64_t maximum_instance_id = std::numeric_limits<std::uint64_t>::max()) noexcept;
    ~RuntimeLayoutManager();

    void bind_document_host(RuntimeLayoutDocumentHost* host) noexcept;

    using MountResult = core::Result<core::MountedLayoutInstanceId, core::Diagnostics>;
    using UpdateResult = core::Result<void, core::Diagnostics>;

    // Ambient Layouts lose interaction as soon as the Activity is published. Until it is revealed,
    // they stay on screen and the overlay stays hidden, so an Activity that ends inside on_mount
    // never shows.
    struct ModalActivity {
        std::optional<core::StageActivityFlowBlockerHandle> handle = std::nullopt;
        bool revealed = false;
        bool operator==(const ModalActivity&) const = default;
    };

    // A publication edits one detached candidate; the document host sees the
    // complete set only once, after every mount and policy has been validated.
    class PublicationDraft {
    public:
        [[nodiscard]] MountResult mount(RuntimeLayoutMountRequest request);
        [[nodiscard]] UpdateResult update(core::MountedLayoutInstanceId id,
                                          RuntimeLayoutMountRequest request);
        [[nodiscard]] bool replace_policy(core::MountedLayoutInstanceId id,
                                          core::MountedLayoutPolicy policy);
        void set_dialogue_document_state(bool visible, bool foreground) noexcept;
        // The running Stage Activity, or nothing. A different one starts unrevealed.
        void
        set_modal_activity(std::optional<core::StageActivityFlowBlockerHandle> activity) noexcept;
        // Retire all predecessor documents in this publication, without
        // changing the manager until admission succeeds.
        void clear() noexcept;

    private:
        friend class RuntimeLayoutManager;
        explicit PublicationDraft(const RuntimeLayoutManager& manager)
            : m_candidate(manager.m_mounted_layouts),
              m_next_instance_id(manager.m_next_instance_id),
              m_maximum_instance_id(manager.m_maximum_instance_id),
              m_dialogue_visible(manager.m_dialogue_visible),
              m_dialogue_foreground(manager.m_dialogue_foreground), m_modal(manager.m_modal)
        {
        }
        std::vector<RuntimeMountedLayout> m_candidate;
        std::uint64_t m_next_instance_id;
        std::uint64_t m_maximum_instance_id;
        bool m_dialogue_visible;
        bool m_dialogue_foreground;
        ModalActivity m_modal;
        bool m_changed = false;
    };
    [[nodiscard]] UpdateResult
    publish(const std::function<UpdateResult(PublicationDraft&)>& prepare,
            const LayoutPublicationAdmission& admit = {});

    [[nodiscard]] MountResult mount(RuntimeLayoutMountRequest request);
    [[nodiscard]] UpdateResult update(core::MountedLayoutInstanceId instance_id,
                                      RuntimeLayoutMountRequest request);
    [[nodiscard]] MountResult mount_builtin_title(bool visible = true);
    [[nodiscard]] MountResult mount_builtin_game_hud(bool visible = true);
    [[nodiscard]] MountResult mount_builtin_pause_menu(bool visible = true);
    [[nodiscard]] MountResult
    mount_game_hud_layout(std::string layout_id,
                          std::optional<std::int32_t> local_order = std::nullopt,
                          bool visible = true);

    [[nodiscard]] bool replace_policy(core::MountedLayoutInstanceId instance_id,
                                      core::MountedLayoutPolicy policy);
    // Shows the overlay and hides ambient Layouts once the Activity has survived on_mount.
    [[nodiscard]] UpdateResult reveal_modal_activity();
    [[nodiscard]] const ModalActivity& modal_activity() const noexcept { return m_modal; }
    [[nodiscard]] bool show(core::MountedLayoutInstanceId instance_id);
    [[nodiscard]] bool hide(core::MountedLayoutInstanceId instance_id);
    [[nodiscard]] bool unmount(core::MountedLayoutInstanceId instance_id);
    void reset();

    [[nodiscard]] const std::vector<RuntimeMountedLayout>& mounted_layouts() const noexcept
    {
        return m_mounted_layouts;
    }
    // The requested policy with a running Stage Activity applied. Use it, not the mounted policy,
    // to decide input, pause, dismissal and visibility.
    [[nodiscard]] core::MountedLayoutPolicy
    effective_policy(const RuntimeMountedLayout& layout) const noexcept;
    // None for a Layout that takes no part in screen input.
    [[nodiscard]] core::LayoutInputMode
    screen_input_mode(const RuntimeMountedLayout& layout) const noexcept;
    [[nodiscard]] const RuntimeMountedLayout* find(core::MountedLayoutInstanceId instance_id) const;
    [[nodiscard]] RuntimeLayoutInputPolicyEvaluation evaluate_input_policy() const noexcept;
    // Whether this Mount is live and may act on player input: visible, interactive and not below
    // the Layout that governs input.
    [[nodiscard]] bool has_input_authority(core::LayoutMountOccurrenceId occurrence) const noexcept;
    // Whether this Mount's displays may send input to their producers: live, and no other Layout
    // blocks gameplay. The Mount's own block does not count.
    [[nodiscard]] bool
    admits_display_input(core::LayoutMountOccurrenceId occurrence) const noexcept;
    [[nodiscard]] std::optional<RuntimeLayoutDismissal> escape_dismissal_target() const noexcept;
    [[nodiscard]] bool dismiss_escape_target(const RuntimeLayoutDismissal& dismissal);

private:
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_candidate(std::vector<RuntimeMountedLayout>& candidate,
                        const LayoutPublicationAdmission& admit, bool dialogue_visible,
                        bool dialogue_foreground, const ModalActivity& modal);

    RuntimeLayoutDocumentHost* m_host = nullptr;
    std::uint64_t m_next_instance_id = 1;
    std::uint64_t m_maximum_instance_id;
    std::vector<RuntimeMountedLayout> m_mounted_layouts;
    bool m_dialogue_visible = false;
    bool m_dialogue_foreground = false;
    ModalActivity m_modal;
};

} // namespace noveltea::presentation

#endif // NOVELTEA_PRESENTATION_RUNTIME_LAYOUT_MANAGER_HPP
