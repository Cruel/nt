#pragma once
#ifndef NOVELTEA_WORLD_PRESENTATION_HPP
#define NOVELTEA_WORLD_PRESENTATION_HPP

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/active_text_layout.hpp"
#include "noveltea/core/compiled_package.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/presentation/runtime_presentation.hpp"
#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/math/geometry.hpp"
#include "noveltea/render/quad_batch.hpp"
#include "noveltea/render/sprite_resources.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace noveltea {

using WorldVideoStream = SpriteVideoStream;
using WorldPreparedVisual = PreparedSpriteVisual;

[[nodiscard]] std::shared_ptr<WorldVideoStream> make_prepared_video_stream(
    assets::AssetManager& assets, core::ResolvedPreparedVideoMotion representation,
    std::string diagnostic_context, Rect content_rect, std::size_t initial_index,
    assets::AssetLease<assets::TextureAsset> initial);

[[nodiscard]] std::shared_ptr<WorldVideoStream>
make_placeholder_video_stream(assets::AssetLease<assets::TextureAsset> texture);

using WorldPreparedHotspotResources = PreparedHotspotResources;

class WorldPresentationResourceResolver : public SpriteResourceResolver {
public:
    ~WorldPresentationResourceResolver() override = default;

    [[nodiscard]] virtual core::Result<WorldPreparedHotspotResources, core::Diagnostics>
    resolve_hotspot(const core::PresentationHotspot& hotspot,
                    std::span<const core::PresentationHotspot> owner_hotspots,
                    std::string_view context) override = 0;
};

struct WorldPresentationImageResource {
    core::AssetId asset_id;
    std::string logical_path;
    MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
    std::optional<std::uint32_t> width = std::nullopt;
    std::optional<std::uint32_t> height = std::nullopt;
};

struct FocusedStageTextFonts {
    assets::FontAssetConfig config;
    std::map<std::string, assets::FontAssetRequest> requests;
};

struct WorldPresentationResourceCatalog {
    std::vector<WorldPresentationImageResource> images;
    std::vector<core::compiled::AnimationResource> animations;
    std::vector<core::PreparedVideo> prepared_videos;
    std::unordered_map<std::string, core::AssetId> resolved_video_assets;
    std::unordered_map<std::string, std::vector<core::compiled::AnimationMarker>>
        resolved_video_markers;
    std::shared_ptr<const core::compiled::Localization> localization;
    std::shared_ptr<const ShaderMaterialProject> text_materials;
    std::shared_ptr<const FocusedStageTextFonts> text_fonts;
    bool text_style_playback = false;
};

class AssetWorldPresentationResourceResolver final : public WorldPresentationResourceResolver {
public:
    explicit AssetWorldPresentationResourceResolver(
        assets::AssetManager& assets,
        assets::AssetLeaseLookupScope lookup_scope = assets::AssetLeaseLookupScope::Runtime)
        : m_assets(assets), m_lookup_scope(lookup_scope)
    {
    }

    core::Result<PreparedStageModel, core::Diagnostics> resolve_model(const core::Model&) override;
    core::DiagnosticResult<std::shared_ptr<const core::PreparedModel>>
    resolve_animation_library(const core::AssetId&) override;
    void bind_project(const core::CompiledProject& project, std::string_view active_locale = {});
    void bind_package(const core::LoadedCompiledPackage& package,
                      std::string_view active_locale = {});
    void install_prepared_video(core::PreparedVideo prepared);
    void install_placeholder_video(core::PlaceholderVideo placeholder);
    void bind_catalog(WorldPresentationResourceCatalog catalog);
    void set_stage_text_shaper(ActiveTextStyledShaper shaper) { m_text_shaper = std::move(shaper); }
    const ActiveTextStyledShaper& stage_text_shaper() const noexcept { return m_text_shaper; }
    [[nodiscard]] core::Result<PreparedStageText, core::Diagnostics>
    resolve_stage_text(const core::StageText& text, std::string_view context) override;
    void clear();
    void set_fixed_preview_sample_time(std::optional<std::uint64_t> time_ms) noexcept
    {
        m_preview_sample_time_ms = time_ms;
    }
    void set_asset_lease_lookup_scope(assets::AssetLeaseLookupScope scope) noexcept
    {
        m_lookup_scope = scope;
    }

    [[nodiscard]] core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve(std::optional<core::AssetId> asset, std::optional<core::MaterialId> material,
            std::string_view context) override;
    [[nodiscard]] core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve_world_mesh(std::optional<core::AssetId> asset, std::optional<core::MaterialId> material,
                       std::string_view context) override;
    [[nodiscard]] core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve_postprocess(core::MaterialId material, std::string_view context) override;
    [[nodiscard]] core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve_simulation(core::MaterialId material, std::string_view context,
                       ShaderRole role) override;
    [[nodiscard]] core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve_region_mask(const core::AssetId& asset, std::string_view context) override;
    [[nodiscard]] core::Result<PreparedRegionHighlight, core::Diagnostics>
    resolve_region_highlight(const std::optional<core::InputRegionMaskDependency>& mask,
                             const core::compiled::HotspotHighlight& highlight,
                             std::string_view context) override;
    [[nodiscard]] core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve_visual(const core::compiled::Visual& visual, std::optional<core::MaterialId> material,
                   std::string_view context) override;
    [[nodiscard]] core::Result<WorldPreparedHotspotResources, core::Diagnostics>
    resolve_hotspot(const core::PresentationHotspot& hotspot,
                    std::span<const core::PresentationHotspot> owner_hotspots,
                    std::string_view context) override;

private:
    [[nodiscard]] core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve_with_role(std::optional<core::AssetId> asset, std::optional<core::MaterialId> material,
                      std::string_view context, ShaderRole role);
    assets::AssetManager& m_assets;
    assets::AssetLeaseLookupScope m_lookup_scope = assets::AssetLeaseLookupScope::Runtime;
    std::unordered_map<std::string, WorldPresentationImageResource> m_images;
    std::unordered_map<std::string, core::compiled::AnimationResource> m_animations;
    std::unordered_map<std::string, core::PreparedVideo> m_prepared_videos;
    std::unordered_map<std::string, core::PlaceholderVideo> m_placeholder_videos;
    std::unordered_map<std::string, core::AssetId> m_resolved_video_assets;
    std::unordered_map<std::string, std::vector<core::compiled::AnimationMarker>>
        m_resolved_video_markers;
    std::optional<std::uint64_t> m_preview_sample_time_ms;
    ActiveTextStyledShaper m_text_shaper;
    std::shared_ptr<const core::compiled::Localization> m_localization;
    std::shared_ptr<const ShaderMaterialProject> m_text_materials;
    std::shared_ptr<const FocusedStageTextFonts> m_text_fonts;
    std::string m_text_locale;
    bool m_text_style_playback = false;
};

struct WorldProjectedRect {
    Rect rect{};
    float rotation_degrees = 0.0f;
    Vec2 rotation_origin{};
};

class WorldPresentationLayoutPolicy {
public:
    [[nodiscard]] static Rect normalized_rect(const core::compiled::NormalizedRect& bounds,
                                              Size viewport) noexcept;
    [[nodiscard]] static WorldProjectedRect
    project_room_rect(const core::compiled::NormalizedRect& bounds,
                      const core::PresentationCamera& camera, Size viewport) noexcept;
};

struct OrderedWorldOverlayBatch {
    std::int32_t order = 0;
    QuadBatch batch;
};

enum class WorldPointerEventKind : std::uint8_t {
    MouseMove,
    MouseDown,
    MouseUp,
    TouchDown,
    TouchMove,
    TouchUp,
    Cancel,
    MouseWheel,
};

// Where a forwarded event came from. Its reference_position holds producer pixels, and lies outside
// the image only during a capture.
struct WorldPointerDisplay {
    core::StageSurfaceEndpoint endpoint;
    bool inside = true;
};

struct WorldPointerEvent {
    WorldPointerEventKind kind = WorldPointerEventKind::MouseMove;
    Vec2 host_position{};
    Vec2 reference_position{};
    std::uint64_t pointer_id = 0;
    bool primary = false;
    bool admitted = false;
    bool secondary = false;
    Vec2 wheel_delta{};
    // A locked mouse event has no position. It carries relative motion instead.
    bool locked = false;
    Vec2 relative_motion{};
    // SDL button number (1=left/touch, 2=middle, 3=right); 0 derives from primary/secondary.
    std::uint8_t button = 0;
    std::optional<WorldPointerDisplay> display = std::nullopt;
};

struct WorldPointerEventResult {
    bool consumed = false;
    bool primary_activation = true;
    bool hit_test_performed = false;
    std::optional<core::compiled::HotspotRef> hit;
    std::optional<core::compiled::HotspotRef> hovered;
    std::optional<core::compiled::HotspotRef> pressed;
    std::optional<core::compiled::ResolvedHotspotTarget> target;
    std::optional<core::TriggerContext> trigger_context;
    std::optional<core::MountedCompositionSignal> composition_signal;
};

struct WorldHotspotDebugObservation {
    std::optional<core::compiled::HotspotRef> hovered;
    std::optional<core::compiled::HotspotRef> pressed;
    std::optional<core::compiled::HotspotRef> under_pointer;
    Vec2 last_mouse_reference{};
    bool last_mouse_valid = false;
    bool capture_active = false;
};

[[nodiscard]] std::string world_hotspot_identity(const core::compiled::HotspotRef& ref);

} // namespace noveltea

#endif // NOVELTEA_WORLD_PRESENTATION_HPP
