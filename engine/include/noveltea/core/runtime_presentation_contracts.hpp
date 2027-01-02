#pragma once
#ifndef NOVELTEA_CORE_RUNTIME_PRESENTATION_CONTRACTS_HPP
#define NOVELTEA_CORE_RUNTIME_PRESENTATION_CONTRACTS_HPP

#include "noveltea/core/audio_spatial_source.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/room_presentation_contracts.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core {

struct StageSnapshot;

enum class PresentationRuntimeMode : std::uint8_t {
    Room,
    Flow,
    Ended
};

struct PresentationMaterialTextureOverride {
    std::string name;
    std::string source;
    bool operator==(const PresentationMaterialTextureOverride&) const = default;
};

struct PresentationMaterialTextureBinding {
    MaterialId material;
    std::string name;
    std::string source;
    bool operator==(const PresentationMaterialTextureBinding&) const = default;
};

struct PresentationCamera {
    compiled::WorldPresentationSpace space;
    compiled::CameraView view;
    bool operator==(const PresentationCamera&) const = default;
};

struct PresentationLayoutStateValue {
    LayoutStateScope scope = LayoutStateScope::Session;
    std::optional<PersistableValue> value;
    bool operator==(const PresentationLayoutStateValue&) const = default;
};

struct PresentationLayoutRoomGeometry {
    compiled::NormalizedRect bounds;
    PresentationCamera camera;
    bool operator==(const PresentationLayoutRoomGeometry&) const = default;
};

struct PresentationMountedLayout {
    MountedLayoutPresentationKey key;
    PresentationOwner owner;
    LayoutId layout;
    MountedLayoutPolicy policy;
    LayoutScaleOverrides scale_overrides{};
    PresentationCompositionGroup composition_group = PresentationCompositionGroup::Interface;
    std::optional<LayoutMountOccurrenceId> occurrence;
    std::vector<LayoutResolvedInput> inputs;
    std::vector<LayoutSignalId> connected_signals;
    std::optional<LayoutStateShape> state_shape;
    std::vector<PresentationLayoutStateValue> state_values;
    std::vector<PresentationMaterialTextureBinding> material_textures;
    std::optional<TriggerContext> trigger_context;
    std::optional<PresentationLayoutRoomGeometry> room_geometry;
    bool dialogue_document = false;
    std::optional<StageNodeKey> hud_controller = std::nullopt;
    // Contract defaults, shown while no Controller supplies the HUD Channel. Live values never
    // enter a publication.
    std::optional<PersistableValue> hud_defaults = std::nullopt;
    // Set only on a Stage Activity's overlay: the Activity rectangle in the game viewport.
    std::optional<compiled::NormalizedRect> activity_bounds = std::nullopt;
    // Durable camera feed port bindings; resolved to live RenderSurfaceLeases by the host.
    std::vector<LayoutFeedBinding> feed_bindings = {};
    bool operator==(const PresentationMountedLayout&) const = default;
};

struct PresentationTextAndChoice {
    std::optional<PresentedTextState> text;
    std::optional<ActiveChoiceState> choice;
    // Realized ActiveText body requiring admission, including a pending localized
    // Room description hidden until its transition settles. Not saved text state.
    std::optional<std::string> active_text_body = std::nullopt;
    bool operator==(const PresentationTextAndChoice&) const = default;
};

struct PresentationDesiredAudio {
    DesiredAudioInstanceId instance;
    PresentationOwner owner;
    compiled::AudioPurpose purpose = compiled::AudioPurpose::Music;
    compiled::AudioPausePolicy pause_policy = compiled::AudioPausePolicy::Gameplay;
    AssetId asset;
    double gain = 1.0;
    double pan = 0.0;
    std::optional<AudioSpatialSource> spatial;
    std::chrono::milliseconds fade_in{0};
    std::chrono::milliseconds fade_out{0};
    std::optional<DesiredAudioReplacementKey> replacement_key;
    compiled::AudioLoopOverride loop_range{};
    std::optional<std::uint64_t> start_ms = std::nullopt;
    // A loop whose spatial target is not presented holds no voice and no lease until it returns.
    [[nodiscard]] bool dormant() const noexcept { return spatial && !spatial->origin; }
    bool operator==(const PresentationDesiredAudio&) const = default;
};

struct PresentationMaterialParameter {
    PresentationOwner owner;
    MaterialOccurrence occurrence;
    MaterialId material;
    std::string parameter;
    std::optional<compiled::MaterialParameterValue> value;
    std::optional<MaterialStandardFacet> standard_facet;
    MaterialClockPolicy clock = MaterialClockPolicy::Gameplay;
    bool operator==(const PresentationMaterialParameter&) const = default;
};

struct AlphaHotspotShape {
    bool operator==(const AlphaHotspotShape&) const = default;
};

struct PresentationHotspotMaterialParameter {
    std::string name;
    std::optional<compiled::MaterialParameterValue> value;
    std::optional<MaterialStandardFacet> standard_facet;
    MaterialClockPolicy clock = MaterialClockPolicy::Gameplay;
    bool operator==(const PresentationHotspotMaterialParameter&) const = default;
};

struct PresentationHotspot {
    compiled::HotspotRef ref;
    std::string label;
    bool condition_eligible = false;
    bool target_available = false;
    compiled::ResolvedHotspotTarget target;
    std::variant<AlphaHotspotShape, compiled::RectHotspotShape> shape;
    std::int32_t input_order = 0;
    compiled::HotspotHighlight highlight;
    std::optional<AssetId> source_image;
    std::uint16_t source_width = 0;
    std::uint16_t source_height = 0;
    std::optional<compiled::RoomPlacementRef> interactable_placement;
    std::optional<compiled::NormalizedRect> interactable_bounds;
    PresentationPlane owner_plane = PresentationPlane::WorldBackground;
    std::int32_t owner_order = 0;
    std::optional<compiled::CursorTarget> cursor;
    std::vector<PresentationHotspotMaterialParameter> material_parameters{};
    std::vector<PresentationMaterialTextureOverride> material_texture_overrides{};
    std::optional<ResolvedRoomInteractableOccurrenceId> interactable_occurrence = std::nullopt;
    bool operator==(const PresentationHotspot&) const = default;
};

struct RuntimePresentationSnapshot {
    RuntimePresentationSnapshot();
    ~RuntimePresentationSnapshot();
    RuntimePresentationSnapshot(const RuntimePresentationSnapshot&);
    RuntimePresentationSnapshot& operator=(const RuntimePresentationSnapshot&);
    RuntimePresentationSnapshot(RuntimePresentationSnapshot&&) noexcept;
    RuntimePresentationSnapshot& operator=(RuntimePresentationSnapshot&&) noexcept;

    PresentationSnapshotRevision revision = PresentationSnapshotRevision::from_number(0);
    PresentationRuntimeMode mode = PresentationRuntimeMode::Flow;
    std::optional<RoomId> current_room;
    std::vector<PresentationMaterialParameter> material_parameters;
    std::vector<DesiredPostprocessEffect> postprocess_effects;
    std::vector<PresentationMountedLayout> layouts;
    PresentationTextAndChoice text_and_choice;
    std::vector<PresentationOwner> active_audio_owners;
    std::vector<PresentationDesiredAudio> desired_audio;
    std::vector<DesiredAudioFilter> desired_audio_filters;
    std::vector<DesiredAudioFilter> effective_audio_filters;
    std::vector<AudioFilterTransitionHint> audio_filter_transitions;
    // Admission-local Skip intent, not durable presentation state.
    bool snap_audio_filters = false;
    std::vector<PresentationHotspot> hotspots;
    // Candidate Stage structure travels with the same presentation revision
    // through mandatory asset readiness, predecessor retention and host admission.
    // RuntimeSession interns unchanged snapshots, so equality is inexpensive.
    std::shared_ptr<const StageSnapshot> stages = nullptr;
    // Shell-owned fallback Dialogue Layout follows Flow ownership, not the
    // shell's requested gameplay visibility alone.
    bool dialogue_visible = false;
    bool dialogue_foreground = false;
    bool operator==(const RuntimePresentationSnapshot&) const = default;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_RUNTIME_PRESENTATION_CONTRACTS_HPP
