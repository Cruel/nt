#pragma once

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/compiled_package.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/presentation/runtime_presentation.hpp"
#include "noveltea/core/runtime_clock.hpp"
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
};

struct WorldPresentationResourceCatalog {
    std::vector<WorldPresentationImageResource> images;
    std::vector<core::compiled::AnimationResource> animations;
    std::vector<core::PreparedVideoMotion> prepared_video_motions;
};

class AssetWorldPresentationResourceResolver final : public WorldPresentationResourceResolver {
public:
    explicit AssetWorldPresentationResourceResolver(
        assets::AssetManager& assets,
        assets::AssetLeaseLookupScope lookup_scope = assets::AssetLeaseLookupScope::Runtime)
        : m_assets(assets), m_lookup_scope(lookup_scope)
    {
    }

    void bind_project(const core::CompiledProject& project, std::string_view active_locale = {});
    void bind_package(const core::LoadedCompiledPackage& package,
                      std::string_view active_locale = {});
    void bind_catalog(WorldPresentationResourceCatalog catalog);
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
    resolve_visual(const core::compiled::Visual& visual, std::optional<core::MaterialId> material,
                   std::string_view context) override;
    [[nodiscard]] core::Result<WorldPreparedHotspotResources, core::Diagnostics>
    resolve_hotspot(const core::PresentationHotspot& hotspot,
                    std::span<const core::PresentationHotspot> owner_hotspots,
                    std::string_view context) override;

private:
    assets::AssetManager& m_assets;
    assets::AssetLeaseLookupScope m_lookup_scope = assets::AssetLeaseLookupScope::Runtime;
    std::unordered_map<std::string, WorldPresentationImageResource> m_images;
    std::unordered_map<std::string, core::compiled::AnimationResource> m_animations;
    std::unordered_map<std::string, core::PreparedVideoMotion> m_prepared_video_motions;
    std::optional<std::uint64_t> m_preview_sample_time_ms;
};

struct WorldFittedRect {
    Rect rect{};
    Rect uv{0.0f, 0.0f, 1.0f, 1.0f};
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
    [[nodiscard]] static WorldFittedRect fit_background(Size viewport, Size texture,
                                                        core::compiled::BackgroundFit fit) noexcept;
    [[nodiscard]] static Rect actor_rect(const core::PresentationActor& actor,
                                         const core::PresentationActorLayer& layer, Size viewport,
                                         Size texture) noexcept;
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
};

struct WorldPointerEvent {
    WorldPointerEventKind kind = WorldPointerEventKind::MouseMove;
    Vec2 host_position{};
    Vec2 reference_position{};
    std::uint64_t pointer_id = 0;
    bool primary = false;
    bool admitted = false;
    bool secondary = false;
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
