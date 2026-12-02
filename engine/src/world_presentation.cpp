#include "noveltea/world_presentation.hpp"
#include "noveltea/render/material_parameter_value.hpp"
#include "noveltea/assets/prepared_video_texture.hpp"
#include "media/video_alpha_session.hpp"

#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <numbers>
#include <tuple>
#include <type_traits>
#include <unordered_set>

namespace noveltea {
namespace {

core::Diagnostic diagnostic(std::string code, std::string message, std::string_view context)
{
    return {.code = std::move(code),
            .message = std::move(message),
            .source_path = std::string(context)};
}

core::PresentationCamera resolved_camera(core::PresentationCamera camera) noexcept
{
    camera.view = core::resolve_canvas_camera_view(camera.space, camera.view);
    return camera;
}

void apply_camera(QuadCommand& command, const core::PresentationCamera& camera,
                  Size viewport) noexcept
{
    const float center_x =
        static_cast<float>(camera.view.center.x / camera.space.size.x) * viewport.width;
    const float center_y =
        static_cast<float>(camera.view.center.y / camera.space.size.y) * viewport.height;
    const float zoom = static_cast<float>(camera.view.zoom);
    command.rect.x = (command.rect.x - center_x) * zoom + viewport.width * 0.5f;
    command.rect.y = (command.rect.y - center_y) * zoom + viewport.height * 0.5f;
    command.rect.width *= zoom;
    command.rect.height *= zoom;
    command.rotation_degrees = static_cast<float>(-camera.view.rotation_degrees);
    command.rotation_origin = {viewport.width * 0.5f, viewport.height * 0.5f};
}

std::string hotspot_identity(const core::compiled::HotspotRef& ref)
{
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::compiled::RoomHotspotRef>)
                return "room/" + value.room.text() + "/hotspot/" + value.hotspot_id.text();
            else
                return "interactable/" + value.interactable.text() + "/hotspot/" +
                       value.hotspot_id.text();
        },
        ref);
}

} // namespace

std::string world_hotspot_identity(const core::compiled::HotspotRef& ref)
{
    return hotspot_identity(ref);
}

namespace {

class PreparedVideoStream final : public WorldVideoStream {
public:
    PreparedVideoStream(assets::AssetManager& assets, core::PreparedVideoMotion representation,
                        std::size_t initial_index, assets::AssetLease<assets::TextureAsset> initial)
        : m_assets(assets), m_representation(std::move(representation)),
          m_generation(initial.cache_key().source_generation), m_current_index(initial_index),
          m_current(std::move(initial)), m_seed(m_current)
    {
        std::uint64_t at = 0;
        for (const auto& frame : m_representation.frames) {
            m_frame_offsets.push_back(at);
            at += frame.duration_ms;
        }
        if (m_seed->video_source)
            m_session = m_seed->video_source->create_session();
    }

    core::Result<std::optional<assets::AssetLease<assets::TextureAsset>>, core::Diagnostics>
    sample(std::uint64_t time_ms) override
    {
        using Sample = core::Result<std::optional<assets::AssetLease<assets::TextureAsset>>,
                                    core::Diagnostics>;
        if (m_state == assets::AssetRequestState::Failed)
            return Sample::success(std::nullopt);
        const auto fail = [&](core::Diagnostics diagnostics) {
            m_pending.reset();
            m_state = assets::AssetRequestState::Failed;
            return Sample::failure(std::move(diagnostics));
        };
        if (!m_session)
            return fail({diagnostic("presentation.video_decoder_unavailable",
                                    "Video media source did not provide an occurrence decoder.",
                                    m_representation.animation.text())});
        if (m_generation != m_assets.source_generation_on_owner())
            return fail(
                {diagnostic("presentation.video_source_changed",
                            "Video stream source generation changed; reconstruct presentation.",
                            m_representation.animation.text())});
        if (m_representation.alpha_webp && !m_alpha &&
            !prepare_alpha(m_frame_offsets[m_current_index]))
            return fail({diagnostic("presentation.video_alpha_decoder_unavailable", m_alpha_error,
                                    m_representation.animation.text())});
        const auto index = core::prepared_video_frame_at(m_representation, time_ms);
        // A late forward sample is useful; a sample from before a loop/rewind is not.
        if (m_pending && m_last_requested_time && time_ms < *m_last_requested_time)
            m_pending_obsolete = true;
        m_last_requested_time = time_ms;
        if (m_pending) {
            const auto pending_state = m_pending.state();
            if (pending_state == assets::AssetRequestState::Failed ||
                pending_state == assets::AssetRequestState::Canceled)
                return fail(m_pending.diagnostics());
            if (pending_state == assets::AssetRequestState::Ready) {
                auto ready = std::move(m_pending).take_ready();
                if (!ready)
                    return fail({diagnostic("presentation.video_frame_unavailable",
                                            "Ready video frame did not yield a texture lease.",
                                            m_representation.animation.text())});
                if (m_session && !m_session_anchor) {
                    m_session_anchor = *ready;
                    m_session_pin = m_session->retain_residency(*ready);
                }
                if ((!m_session || !m_pending_obsolete) &&
                    !present_sample(std::move(*ready), m_pending_index))
                    return fail({diagnostic("presentation.video_alpha_sample_failed", m_alpha_error,
                                            m_representation.animation.text())});
            }
        }
        if (m_session && index == m_seed_index) {
            if (!present_sample(m_seed, m_seed_index))
                return fail({diagnostic("presentation.video_alpha_sample_failed", m_alpha_error,
                                        m_representation.animation.text())});
        }
        if (index == m_current_index) {
            // Loop wrap must not cancel a slow seek before it can ever produce a sample.
            m_state = assets::AssetRequestState::Ready;
            m_current.mark_used_on_owner();
            return Sample::success(m_current);
        }
        // Let a slow decode finish instead of starving it as the requested playhead advances.
        if (!m_pending) {
            auto request = assets::prepared_video_texture_request(m_representation, index);
            request.video_session = m_session;
            if (m_session)
                request.video_sample->revision = ++m_sample_revision;
            // First occurrence allocation is visible demand, not deferrable background prefetch.
            const auto urgency = m_session && !m_session_anchor
                                     ? assets::AssetRequestUrgency::Blocking
                                     : assets::AssetRequestUrgency::Background;
            auto requested =
                m_assets.request_texture(request, assets::AssetRequestReason::Demand, urgency);
            if (!requested)
                return fail({std::move(requested).error()});
            m_pending = std::move(*requested.value_if());
            m_pending_index = index;
            m_pending_obsolete = false;
        }
        m_state = m_pending.state();
        if (m_state == assets::AssetRequestState::Failed ||
            m_state == assets::AssetRequestState::Canceled)
            return fail(m_pending.diagnostics());
        if (m_state == assets::AssetRequestState::Ready) {
            auto ready = std::move(m_pending).take_ready();
            if (!ready)
                return fail({diagnostic("presentation.video_frame_unavailable",
                                        "Ready video frame did not yield a texture lease.",
                                        m_representation.animation.text())});
            if (m_session && !m_session_anchor) {
                m_session_anchor = *ready;
                m_session_pin = m_session->retain_residency(*ready);
            }
            if ((!m_session || !m_pending_obsolete) &&
                !present_sample(std::move(*ready), m_pending_index))
                return fail({diagnostic("presentation.video_alpha_sample_failed", m_alpha_error,
                                        m_representation.animation.text())});
        }
        m_current.mark_used_on_owner();
        return Sample::success(m_current);
    }

    void suspend() noexcept override
    {
        if (m_pending && m_session && !m_session_anchor &&
            m_pending.state() == assets::AssetRequestState::Ready) {
            if (auto ready = std::move(m_pending).take_ready()) {
                m_session_anchor = *ready;
                m_session_pin = m_session->retain_residency(*ready);
            }
        }
        m_pending.reset();
        if (m_state != assets::AssetRequestState::Failed)
            m_state = assets::AssetRequestState::Ready;
    }
    assets::AssetRequestState state() const noexcept override { return m_state; }
    const char* backend() const noexcept override
    {
        if (m_session && std::string_view(m_session->backend()) != "pending")
            return m_session->backend();
        return m_seed->video_session ? m_seed->video_session->backend() : "browser-media";
    }
    std::string fallback_reason() const override
    {
        if (m_session && std::string_view(m_session->backend()) != "pending")
            return m_session->fallback_reason();
        return m_seed->video_session ? m_seed->video_session->fallback_reason() : std::string{};
    }
    bool frame_addressable() const noexcept override { return true; }
    bool has_alpha_mask() const noexcept override
    {
        return m_representation.alpha_webp.has_value();
    }
    std::uint64_t alpha_upload_count() const noexcept override
    {
        return m_alpha ? m_alpha->upload_count() : 0;
    }
    std::optional<Texture> alpha_mask() const noexcept override
    {
        return m_alpha && m_alpha->ready() ? std::optional{m_alpha->texture()} : std::nullopt;
    }
    std::optional<float> alpha_at(float u, float v) const noexcept override
    {
        return m_alpha ? m_alpha->alpha_at(u, v) : std::nullopt;
    }
    bool sample_ready(std::uint64_t time_ms) const noexcept override
    {
        return m_state != assets::AssetRequestState::Failed &&
               m_generation == m_assets.source_generation_on_owner() &&
               (!m_representation.alpha_webp || (m_alpha && m_alpha->ready())) &&
               m_current_index == core::prepared_video_frame_at(m_representation, time_ms);
    }

private:
    bool prepare_alpha(std::uint64_t initial_time)
    {
        if (!m_representation.alpha_webp)
            return true;
        if (!m_representation.browser_video) {
            m_alpha_error = "Transparent video has no canvas extent.";
            return false;
        }
        const auto path = "project:/" + m_representation.alpha_webp->path;
        const auto source = m_assets.stat(path);
        if (!source || source.value->uncompressed_size > 128u * 1024u * 1024u) {
            m_alpha_error = "Prepared alpha WebP is missing or exceeds the source budget.";
            return false;
        }
        const auto bytes = m_assets.read_binary(path);
        if (!bytes) {
            m_alpha_error = "Prepared alpha WebP cannot be read: " + bytes.error.message;
            return false;
        }
        const auto duration = core::prepared_video_duration_ms(m_representation);
        if (!duration) {
            m_alpha_error = "Prepared alpha motion has an invalid duration.";
            return false;
        }
        auto session = media::make_video_alpha_session(
            bytes.value->bytes, m_representation.browser_video->width,
            m_representation.browser_video->height, *duration, m_alpha_error);
        if (!session || !session->sample(initial_time, m_alpha_error))
            return false;
        m_alpha = std::move(session);
        return true;
    }

    bool present_sample(assets::AssetLease<assets::TextureAsset> sample, std::size_t index)
    {
        // Publish alpha first; the new color lease is never exposed with an old
        // alpha mask if decoding or upload fails. Both consumers see one pair.
        if (m_alpha && !m_alpha->sample(m_frame_offsets[index], m_alpha_error))
            return false;
        m_current = std::move(sample);
        m_current_index = index;
        if (m_session)
            m_session->set_presented_texture_on_owner(m_current->handle);
        return true;
    }

    assets::AssetManager& m_assets;
    core::PreparedVideoMotion m_representation;
    assets::AssetSourceGeneration m_generation;
    std::size_t m_current_index;
    assets::AssetLease<assets::TextureAsset> m_current;
    assets::AssetLease<assets::TextureAsset> m_seed;
    std::unique_ptr<media::VideoAlphaSession> m_alpha;
    std::vector<std::uint64_t> m_frame_offsets;
    std::string m_alpha_error;
    std::size_t m_seed_index = m_current_index;
    std::shared_ptr<assets::VideoTextureSession> m_session;
    std::optional<assets::AssetLease<assets::TextureAsset>> m_session_anchor;
    std::shared_ptr<assets::VideoTextureResidencyPin> m_session_pin;
    std::uint64_t m_sample_revision = 0;
    std::size_t m_pending_index = 0;
    bool m_pending_obsolete = false;
    std::optional<std::uint64_t> m_last_requested_time;
    assets::AssetRequestHandle<assets::TextureAsset> m_pending;
    assets::AssetRequestState m_state = assets::AssetRequestState::Ready;
};

} // namespace

std::string prepared_video_motion_key(const core::AnimationId& animation,
                                      const core::AnimationMotionId& motion)
{
    return animation.text() + "\n" + motion.text();
}

void AssetWorldPresentationResourceResolver::bind_project(const core::CompiledProject& project,
                                                          std::string_view active_locale)
{
    WorldPresentationResourceCatalog catalog;
    for (const auto& asset : project.assets()) {
        if (asset.kind != core::compiled::AssetKind::Image)
            continue;
        const auto* resolved = project.resolve_asset(asset.id, active_locale);
        if (resolved == nullptr || resolved->kind != core::compiled::AssetKind::Image)
            continue;
        assert(resolved->sampling.has_value());
        const auto sampler = *resolved->sampling == core::compiled::ImageSampling::Nearest
                                 ? MaterialTextureSampler::ClampNearest
                                 : MaterialTextureSampler::ClampLinear;
        catalog.images.push_back({.asset_id = asset.id,
                                  .logical_path = "project:/" + resolved->path,
                                  .sampler = sampler});
    }
    catalog.animations = project.animations();
    bind_catalog(std::move(catalog));
}

void AssetWorldPresentationResourceResolver::bind_package(
    const core::LoadedCompiledPackage& package, std::string_view active_locale)
{
    bind_project(package.project(), active_locale);
    for (const auto& prepared : package.prepared_media().motions)
        m_prepared_video_motions.emplace(
            prepared_video_motion_key(prepared.animation, prepared.motion), prepared);
}

void AssetWorldPresentationResourceResolver::bind_catalog(WorldPresentationResourceCatalog catalog)
{
    m_images.clear();
    for (auto& image : catalog.images)
        m_images.emplace(image.asset_id.text(), std::move(image));
    m_animations.clear();
    for (auto& animation : catalog.animations)
        m_animations.emplace(animation.id.text(), std::move(animation));
    m_prepared_video_motions.clear();
    for (auto& prepared : catalog.prepared_video_motions)
        m_prepared_video_motions.emplace(
            prepared_video_motion_key(prepared.animation, prepared.motion), std::move(prepared));
}

void AssetWorldPresentationResourceResolver::clear()
{
    m_preview_sample_time_ms.reset();
    m_images.clear();
    m_animations.clear();
    m_prepared_video_motions.clear();
}

core::Result<WorldPreparedVisual, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve(std::optional<core::AssetId> asset,
                                                std::optional<core::MaterialId> material,
                                                std::string_view context)
{
    WorldPreparedVisual result;
    if (asset) {
        const auto found = m_images.find(asset->text());
        if (found == m_images.end()) {
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure({diagnostic(
                "presentation.world_asset_unresolved",
                "World presentation image is not in the prepared project catalog: " + asset->text(),
                context)});
        }
        const assets::TextureAssetRequest request{.path = found->second.logical_path,
                                                  .sampler = found->second.sampler};
        const auto* lease = m_assets.leased_texture_on_owner(request, m_lookup_scope);
        if (lease == nullptr) {
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure({diagnostic(
                "presentation.world_texture_lease_missing",
                "Mandatory world texture is not resident: " + found->second.logical_path + " (" +
                    m_assets.describe_texture_lease_lookup_on_owner(request, m_lookup_scope) + ")",
                context)});
        }
        lease->mark_used_on_owner();
        result.texture = lease->asset();
        result.texture_lease = *lease;
        if (result.texture->width == 0 || result.texture->height == 0) {
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure({diagnostic(
                "presentation.world_texture_dimensions_invalid",
                "Prepared world texture has zero dimensions: " + found->second.logical_path,
                context)});
        }
    }
    if (material) {
        const assets::MaterialAssetRequest request{.id = material->text()};
        const auto* lease = m_assets.leased_material_on_owner(request, m_lookup_scope);
        if (lease == nullptr) {
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure({diagnostic(
                "presentation.world_material_lease_missing",
                "Mandatory world material is not resident: " + material->text(), context)});
        }
        lease->mark_used_on_owner();
        const MaterialDefinition* definition = lease->asset().definition;
        if (definition == nullptr || definition->role != ShaderRole::Engine2D) {
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure({diagnostic(
                "presentation.world_material_role_invalid",
                "World presentation material must declare the engine-2d role: " + material->text(),
                context)});
        }
        result.material = MaterialId(material->text());
        result.material_lease = *lease;
    }
    return core::Result<WorldPreparedVisual, core::Diagnostics>::success(std::move(result));
}

core::Result<WorldPreparedVisual, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_visual(const core::compiled::Visual& visual,
                                                       std::optional<core::MaterialId> material,
                                                       std::string_view context)
{
    if (const auto* image = std::get_if<core::compiled::ImageVisual>(&visual))
        return resolve(image->image, material, context);

    const auto& selection = std::get<core::compiled::AnimationVisual>(visual);
    const auto resource = m_animations.find(selection.animation.text());
    if (resource == m_animations.end()) {
        return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
            {diagnostic("presentation.world_animation_unresolved",
                        "World presentation Animation is not in the prepared project catalog: " +
                            selection.animation.text(),
                        context)});
    }
    const auto motion_id = selection.motion.value_or(resource->second.default_motion);
    const auto motion = std::ranges::find_if(
        resource->second.motions, [&](const auto& candidate) { return candidate.id == motion_id; });
    if (motion == resource->second.motions.end()) {
        return core::Result<WorldPreparedVisual, core::Diagnostics>::failure({diagnostic(
            "presentation.world_animation_motion_unresolved",
            "World presentation Animation motion is unavailable: " + motion_id.text(), context)});
    }

    const auto policy = selection.playback.value_or(core::MotionPlaybackPolicy{});
    const core::PreparedVideoMotion* prepared_video = nullptr;
    std::optional<std::uint64_t> prepared_video_duration;
    if (motion->kind == core::compiled::AnimationMotionKind::Video) {
        const auto prepared = m_prepared_video_motions.find(
            prepared_video_motion_key(selection.animation, motion_id));
        if (prepared == m_prepared_video_motions.end())
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
                {diagnostic("presentation.world_video_representation_unresolved",
                            "World presentation video Animation has no prepared representation: " +
                                selection.animation.text() + "/" + motion_id.text(),
                            context)});
        prepared_video = &prepared->second;
        std::uint64_t duration = 0;
        for (const auto& frame : prepared_video->frames) {
            if (frame.duration_ms > std::numeric_limits<std::uint64_t>::max() - duration)
                return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
                    {diagnostic("presentation.world_video_duration_invalid",
                                "Prepared video Animation duration overflows.", context)});
            duration += frame.duration_ms;
        }
        prepared_video_duration = duration;
    }
    const auto initial =
        core::compiled::motion_initial_time(*motion, policy, prepared_video_duration);
    if (!initial)
        return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
            {diagnostic("presentation.world_animation_policy_invalid",
                        "Invalid motion playback policy or initial marker", context)});
    auto material_result = resolve(std::nullopt, material, context);
    if (!material_result)
        return material_result;
    WorldPreparedVisual result = std::move(*material_result.value_if());
    result.logical_size = Size{static_cast<float>(resource->second.canvas.width),
                               static_cast<float>(resource->second.canvas.height)};
    result.animation_key = std::to_string(selection.animation.text().size()) + ":" +
                           selection.animation.text() + ":" +
                           std::to_string(motion_id.text().size()) + ":" + motion_id.text() + ":" +
                           std::to_string(resource->second.canvas.width) + "x" +
                           std::to_string(resource->second.canvas.height);
    result.animation_motion = motion_id;
    result.motion_policy = selection.playback;
    result.motion_initial_ms = *initial;
    result.motion_loop_ms =
        core::compiled::motion_loop_times(*motion, policy, prepared_video_duration);
    if (prepared_video) {
        result.animation_key += ":video:" + prepared_video->content_hash;
        const auto seed_phase =
            m_preview_sample_time_ms
                ? core::raster_motion_phase(policy, *prepared_video_duration, result.motion_loop_ms,
                                            *initial,
                                            std::chrono::milliseconds(*m_preview_sample_time_ms))
                : static_cast<long double>(*initial);
        const auto initial_index =
            core::prepared_video_frame_at(*prepared_video, static_cast<std::uint64_t>(seed_phase));
        result.animation_frames.reserve(prepared_video->frames.size());
        for (std::size_t index = 0; index < prepared_video->frames.size(); ++index) {
            const auto& frame = prepared_video->frames[index];
            const auto logical_path = "project:/" + frame.path;
            const auto request = assets::prepared_video_texture_request(*prepared_video, index);
            result.animation_key += ":" + frame.path + ":" + std::to_string(frame.duration_ms);
            if (index != initial_index) {
                result.animation_frames.push_back({frame.duration_ms, {}, std::nullopt});
                continue;
            }
            const auto* lease = m_assets.leased_texture_on_owner(request, m_lookup_scope);
            if (lease == nullptr)
                return core::Result<WorldPreparedVisual, core::Diagnostics>::failure({diagnostic(
                    "presentation.world_video_frame_lease_missing",
                    "Prepared video Animation frame is not resident: " + logical_path + " (" +
                        m_assets.describe_texture_lease_lookup_on_owner(request, m_lookup_scope) +
                        ")",
                    std::string(context) + "/frame/" + std::to_string(index))});
            lease->mark_used_on_owner();
            result.animation_frames.push_back({frame.duration_ms, lease->asset(), *lease});
            result.texture = lease->asset();
            result.texture_lease = *lease;
            result.video_stream = std::make_shared<PreparedVideoStream>(m_assets, *prepared_video,
                                                                        initial_index, *lease);
        }
    } else {
        result.animation_frames.reserve(motion->frames.size());
        for (std::size_t index = 0; index < motion->frames.size(); ++index) {
            const auto& frame = motion->frames[index];
            auto frame_result = resolve(frame.image, std::nullopt,
                                        std::string(context) + "/frame/" + std::to_string(index));
            if (!frame_result)
                return frame_result;
            auto prepared = std::move(*frame_result.value_if());
            if (!prepared.texture) {
                return core::Result<WorldPreparedVisual, core::Diagnostics>::failure({diagnostic(
                    "presentation.world_animation_frame_unresolved",
                    "World presentation Animation frame did not resolve to a texture: " +
                        frame.image.text(),
                    context)});
            }
            result.animation_key += ":" + std::to_string(frame.image.text().size()) + ":" +
                                    frame.image.text() + ":" + std::to_string(frame.duration_ms);
            result.animation_frames.push_back(
                {frame.duration_ms, *prepared.texture, std::move(prepared.texture_lease)});
        }
    }
    if (!prepared_video && !result.animation_frames.empty()) {
        result.texture = result.animation_frames.front().texture;
        result.texture_lease = result.animation_frames.front().texture_lease;
    }
    return core::Result<WorldPreparedVisual, core::Diagnostics>::success(std::move(result));
}

core::Result<WorldPreparedHotspotResources, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_hotspot(
    const core::PresentationHotspot& hotspot,
    std::span<const core::PresentationHotspot> owner_hotspots, std::string_view context)
{
    WorldPreparedHotspotResources result;
    if (std::holds_alternative<core::compiled::NoHotspotHighlight>(hotspot.highlight))
        return core::Result<WorldPreparedHotspotResources, core::Diagnostics>::success(
            std::move(result));

    const bool custom = std::holds_alternative<core::compiled::RectHotspotShape>(hotspot.shape);
    if (const auto* authored =
            std::get_if<core::compiled::MaterialHotspotHighlight>(&hotspot.highlight)) {
        const assets::MaterialAssetRequest request{.id = authored->material.text()};
        const auto* lease = m_assets.leased_material_on_owner(request, m_lookup_scope);
        if (lease == nullptr || lease->asset().definition == nullptr ||
            lease->asset().definition->role != ShaderRole::HotspotOverlay) {
            return core::Result<WorldPreparedHotspotResources, core::Diagnostics>::failure(
                {diagnostic("presentation.hotspot_material_lease_missing",
                            "Mandatory hotspot-overlay Material is unavailable: " +
                                authored->material.text(),
                            context)});
        }
        lease->mark_used_on_owner();
        result.material = MaterialId(authored->material.text());
        result.material_lease = *lease;
    } else {
        result.material = MaterialId(std::string(custom ? builtin_hotspot_custom_material_id
                                                        : builtin_hotspot_alpha_material_id));
    }

    if (custom) {
        assets::HotspotMaskAssetRequest request{
            .owner = std::visit(
                [](const auto& ref) -> core::compiled::HotspotOwnerRef {
                    using T = std::decay_t<decltype(ref)>;
                    if constexpr (std::is_same_v<T, core::compiled::RoomHotspotRef>)
                        return core::compiled::RoomHotspotOwnerRef{ref.room};
                    else
                        return core::compiled::InteractableHotspotOwnerRef{ref.interactable};
                },
                hotspot.ref),
            .width = hotspot.source_width,
            .height = hotspot.source_height,
            .regions = {}};
        for (const auto& candidate : owner_hotspots) {
            if (const auto* shape =
                    std::get_if<core::compiled::RectHotspotShape>(&candidate.shape)) {
                const auto hotspot =
                    std::visit([](const auto& ref) { return ref.hotspot_id; }, candidate.ref);
                for (const auto& bounds : core::compiled::hotspot_motion_coverage_regions(*shape))
                    request.regions.push_back({hotspot, bounds});
            }
        }
        const auto* lease = m_assets.leased_hotspot_mask_on_owner(request, m_lookup_scope);
        if (lease == nullptr) {
            return core::Result<WorldPreparedHotspotResources, core::Diagnostics>::failure(
                {diagnostic("presentation.hotspot_mask_lease_missing",
                            "Mandatory generated hotspot mask is unavailable", context)});
        }
        lease->mark_used_on_owner();
        result.mask = lease->asset();
        result.mask_lease = *lease;
    }
    return core::Result<WorldPreparedHotspotResources, core::Diagnostics>::success(
        std::move(result));
}

Rect WorldPresentationLayoutPolicy::normalized_rect(const core::compiled::NormalizedRect& bounds,
                                                    Size viewport) noexcept
{
    return {static_cast<float>(bounds.x) * viewport.width,
            static_cast<float>(bounds.y) * viewport.height,
            static_cast<float>(bounds.width) * viewport.width,
            static_cast<float>(bounds.height) * viewport.height};
}

WorldProjectedRect
WorldPresentationLayoutPolicy::project_room_rect(const core::compiled::NormalizedRect& bounds,
                                                 const core::PresentationCamera& camera,
                                                 Size viewport) noexcept
{
    QuadCommand command;
    command.rect = normalized_rect(bounds, viewport);
    apply_camera(command, resolved_camera(camera), viewport);
    return {command.rect, command.rotation_degrees, command.rotation_origin};
}

WorldFittedRect
WorldPresentationLayoutPolicy::fit_background(Size viewport, Size texture,
                                              core::compiled::BackgroundFit fit) noexcept
{
    const auto fitted = core::fit_canvas_raster(viewport, texture, fit);
    return {fitted.bounds, fitted.source_uv};
}

Rect WorldPresentationLayoutPolicy::actor_rect(const core::PresentationActor& actor,
                                               const core::PresentationActorLayer& layer,
                                               Size viewport, Size texture) noexcept
{
    if (texture.width <= 0.0f || texture.height <= 0.0f)
        texture = {viewport.width * 0.32f, viewport.height * 0.78f};
    const float scale = static_cast<float>(layer.scale * actor.placement.scale);
    const float width = texture.width * scale;
    const float height = texture.height * scale;

    float anchor_x = viewport.width * 0.5f;
    float anchor_y = viewport.height;
    if (actor.room_bounds) {
        const Rect bounds = normalized_rect(*actor.room_bounds, viewport);
        anchor_x = bounds.x + bounds.width * 0.5f;
        anchor_y = bounds.y + bounds.height;
    } else {
        switch (actor.placement.position) {
        case core::compiled::ActorPosition::Left:
            anchor_x = viewport.width * 0.25f;
            break;
        case core::compiled::ActorPosition::Right:
            anchor_x = viewport.width * 0.75f;
            break;
        case core::compiled::ActorPosition::Center:
        case core::compiled::ActorPosition::Custom:
            break;
        }
    }

    anchor_x += static_cast<float>(actor.placement.offset.x) * viewport.width;
    anchor_y += static_cast<float>(actor.placement.offset.y) * viewport.height;
    anchor_x += static_cast<float>(layer.offset.x) * scale;
    anchor_y += static_cast<float>(layer.offset.y) * scale;
    return {anchor_x - static_cast<float>(layer.anchor.x) * width,
            anchor_y - static_cast<float>(layer.anchor.y) * height, width, height};
}

} // namespace noveltea
