#include "noveltea/world_presentation.hpp"
#include "noveltea/core/video_motion_markers.hpp"
#include "noveltea/assets/structured_prefetch.hpp"
#include "noveltea/core/prepared_model_paths.hpp"
#include "noveltea/render/material_parameter_value.hpp"
#include "noveltea/render/stage_text_resources.hpp"
#include "noveltea/assets/prepared_video_texture.hpp"
#include "media/video_alpha_session.hpp"

#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/message_realization.hpp"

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
    PreparedVideoStream(assets::AssetManager& assets,
                        core::ResolvedPreparedVideoMotion representation,
                        std::string diagnostic_context, Rect content_rect,
                        std::size_t initial_index, assets::AssetLease<assets::TextureAsset> initial)
        : m_assets(assets), m_representation(std::move(representation)),
          m_context(std::move(diagnostic_context)), m_content_rect(content_rect),
          m_generation(initial.cache_key().source_generation), m_current_index(initial_index),
          m_current(std::move(initial)), m_seed(m_current)
    {
        if (m_seed->video_source)
            m_session = m_seed->video_source->create_session();
        // A draw can precede the first sample request, and one without its mask rejects the whole
        // presentation update. On failure sample() tries again and reports the error.
        if (has_alpha_mask())
            static_cast<void>(
                prepare_alpha(m_representation.frames[m_current_index].source_time_ms));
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
                                    m_context)});
        if (m_generation != m_assets.source_generation_on_owner())
            return fail({diagnostic(
                "presentation.video_source_changed",
                "Video stream source generation changed; reconstruct presentation.", m_context)});
        if ((m_representation.alpha_webp || m_representation.static_image_mask_path) && !m_alpha &&
            !prepare_alpha(m_representation.frames[m_current_index].source_time_ms))
            return fail({diagnostic("presentation.video_alpha_decoder_unavailable", m_alpha_error,
                                    m_context)});
        const auto index = core::prepared_video_frame_at(m_representation, time_ms);
        const auto target_source = m_representation.frames[index].source_sample_index;
        // A late forward sample is useful; a sample from before a loop/rewind is not.
        if (m_pending && m_last_requested_time && time_ms < *m_last_requested_time)
            m_pending_obsolete = true;
        m_last_requested_time = time_ms;
        if (m_pending) {
            const auto pending_state = m_pending.state();
            if (pending_state == assets::AssetRequestState::Failed ||
                pending_state == assets::AssetRequestState::Canceled)
                return fail(m_pending.diagnostics());
            if (pending_state == assets::AssetRequestState::Ready &&
                (m_pending_obsolete || !m_alpha || m_alpha->can_advance())) {
                auto ready = std::move(m_pending).take_ready();
                if (!ready)
                    return fail({diagnostic("presentation.video_frame_unavailable",
                                            "Ready video frame did not yield a texture lease.",
                                            m_context)});
                if (m_session && !m_session_anchor) {
                    m_session_anchor = *ready;
                    m_session_pin = m_session->retain_residency(*ready);
                }
                if ((!m_session || !m_pending_obsolete) &&
                    !present_sample(std::move(*ready), m_pending_index))
                    return fail({diagnostic("presentation.video_alpha_sample_failed", m_alpha_error,
                                            m_context)});
            }
        }
        if (m_session &&
            target_source == m_representation.frames[m_seed_index].source_sample_index &&
            target_source != m_representation.frames[m_current_index].source_sample_index &&
            (!m_alpha || m_alpha->can_advance())) {
            if (!present_sample(m_seed, index))
                return fail({diagnostic("presentation.video_alpha_sample_failed", m_alpha_error,
                                        m_context)});
        }
        if (target_source == m_representation.frames[m_current_index].source_sample_index) {
            // Loop wrap or held source sample must not cancel an in-flight decode.
            m_current_index = index;
            m_state = assets::AssetRequestState::Ready;
            m_current.mark_used_on_owner();
            return Sample::success(m_current);
        }
        // Let a slow decode finish instead of starving it as the requested playhead advances.
        if (!m_pending && (!m_session->replay_upload_available_on_owner() ||
                           (m_alpha && !m_alpha->can_advance()))) {
            // Both color pages (or the alpha ring) are owned by a complete
            // sample and the speculative stream page. Hold, then resume once
            // a valid frame retires the previous sample; never overwrite it.
            m_current.mark_used_on_owner();
            return Sample::success(m_current);
        }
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
        if (m_state == assets::AssetRequestState::Ready &&
            (m_pending_obsolete || !m_alpha || m_alpha->can_advance())) {
            auto ready = std::move(m_pending).take_ready();
            if (!ready)
                return fail(
                    {diagnostic("presentation.video_frame_unavailable",
                                "Ready video frame did not yield a texture lease.", m_context)});
            if (m_session && !m_session_anchor) {
                m_session_anchor = *ready;
                m_session_pin = m_session->retain_residency(*ready);
            }
            if ((!m_session || !m_pending_obsolete) &&
                !present_sample(std::move(*ready), m_pending_index))
                return fail({diagnostic("presentation.video_alpha_sample_failed", m_alpha_error,
                                        m_context)});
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
        return m_representation.alpha_webp.has_value() ||
               m_representation.static_image_mask_path.has_value();
    }
    std::uint64_t alpha_upload_count() const noexcept override
    {
        return m_alpha ? m_alpha->upload_count() : 0;
    }
    std::optional<Texture> alpha_mask() const noexcept override
    {
        return m_alpha && m_alpha->ready() ? std::optional{m_alpha->texture()} : std::nullopt;
    }
    std::shared_ptr<const SpriteVideoAlphaSample> retain_alpha_sample() const override
    {
        return m_alpha ? m_alpha->retain_sample() : nullptr;
    }
    std::shared_ptr<const SpriteVideoAlphaHighlight>
    prepare_alpha_highlight(float threshold, std::string& error) override
    {
        if (!has_alpha_mask()) {
            error = "Video motion has no prepared alpha coverage.";
            return {};
        }
        if (!m_alpha && !prepare_alpha(m_representation.frames[m_current_index].source_time_ms)) {
            error = m_alpha_error;
            return {};
        }
        return m_alpha->prepare_highlight(threshold, m_assets, error);
    }
    std::optional<float> alpha_at(float u, float v) const noexcept override
    {
        if (!m_alpha)
            return std::nullopt;
        if (!std::isfinite(u) || !std::isfinite(v) || u < 0.0f || v < 0.0f || u > 1.0f || v > 1.0f)
            return std::nullopt;
        if (m_content_rect.width <= 0.0f || m_content_rect.height <= 0.0f)
            return 0.0f;
        if (u < m_content_rect.x || u > m_content_rect.x + m_content_rect.width ||
            v < m_content_rect.y || v > m_content_rect.y + m_content_rect.height)
            return 0.0f;
        return m_alpha->alpha_at((u - m_content_rect.x) / m_content_rect.width,
                                 (v - m_content_rect.y) / m_content_rect.height);
    }
    std::array<std::uint32_t, 2> alpha_extent() const noexcept override
    {
        if (!m_alpha || !m_alpha->ready())
            return {};
        return {m_alpha->width(), m_alpha->height()};
    }
    bool sample_ready(std::uint64_t time_ms) const noexcept override
    {
        const auto target = core::prepared_video_frame_at(m_representation, time_ms);
        return m_state != assets::AssetRequestState::Failed &&
               m_generation == m_assets.source_generation_on_owner() &&
               (!has_alpha_mask() || (m_alpha && m_alpha->ready())) &&
               m_representation.frames[m_current_index].source_sample_index ==
                   m_representation.frames[target].source_sample_index;
    }

private:
    bool prepare_alpha(std::uint64_t initial_source_time)
    {
        if (m_representation.static_image_mask_path) {
            const auto& path = *m_representation.static_image_mask_path;
            const auto source = m_assets.stat(path);
            if (!source || source.value->uncompressed_size > 128u * 1024u * 1024u) {
                m_alpha_error = "External image mask is missing or exceeds the source budget.";
                return false;
            }
            const auto bytes = m_assets.read_binary(path);
            if (!bytes) {
                m_alpha_error = "External image mask cannot be read: " + bytes.error.message;
                return false;
            }
            auto session =
                media::make_static_image_video_alpha_session(bytes.value->bytes, m_alpha_error);
            if (!session || !session->ready())
                return false;
            m_alpha = std::move(session);
            return true;
        }
        if (!m_representation.alpha_webp)
            return true;
        const auto& alpha = *m_representation.alpha_webp;
        const auto path = "project:/" + alpha.path;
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
        const auto alpha_duration =
            m_representation.alpha_source_duration_ms.value_or(m_representation.source_duration_ms);
        if (alpha_duration == 0) {
            m_alpha_error = "Prepared alpha video has an invalid duration.";
            return false;
        }
        auto session = media::make_video_alpha_session(bytes.value->bytes, alpha.width,
                                                       alpha.height, alpha_duration, m_alpha_error);
        if (!session || !session->sample(initial_source_time, m_alpha_error))
            return false;
        m_alpha = std::move(session);
        return true;
    }

    bool present_sample(assets::AssetLease<assets::TextureAsset> sample, std::size_t index)
    {
        // Publish alpha first; the new color lease is never exposed with an old
        // alpha mask if decoding or upload fails. Both consumers see one pair.
        if (m_alpha &&
            m_representation.frames[index].source_sample_index !=
                m_representation.frames[m_current_index].source_sample_index &&
            !m_alpha->sample(m_representation.frames[index].source_time_ms, m_alpha_error))
            return false;
        m_current = std::move(sample);
        m_current_index = index;
        if (m_session)
            m_session->set_presented_texture_on_owner(m_current->handle);
        return true;
    }

    assets::AssetManager& m_assets;
    core::ResolvedPreparedVideoMotion m_representation;
    std::string m_context;
    Rect m_content_rect{0.0f, 0.0f, 1.0f, 1.0f};
    assets::AssetSourceGeneration m_generation;
    std::size_t m_current_index;
    assets::AssetLease<assets::TextureAsset> m_current;
    assets::AssetLease<assets::TextureAsset> m_seed;
    std::unique_ptr<media::VideoAlphaSession> m_alpha;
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

class PlaceholderVideoStream final : public WorldVideoStream {
public:
    explicit PlaceholderVideoStream(assets::AssetLease<assets::TextureAsset> texture)
        : m_texture(std::move(texture))
    {
    }

    core::Result<std::optional<assets::AssetLease<assets::TextureAsset>>, core::Diagnostics>
    sample(std::uint64_t) override
    {
        m_texture.mark_used_on_owner();
        return core::Result<std::optional<assets::AssetLease<assets::TextureAsset>>,
                            core::Diagnostics>::success(m_texture);
    }

    void suspend() noexcept override {}
    assets::AssetRequestState state() const noexcept override
    {
        return assets::AssetRequestState::Ready;
    }
    const char* backend() const noexcept override { return "placeholder"; }
    bool frame_addressable() const noexcept override { return true; }
    bool sample_ready(std::uint64_t) const noexcept override { return true; }

private:
    assets::AssetLease<assets::TextureAsset> m_texture;
};

} // namespace

std::shared_ptr<WorldVideoStream> make_prepared_video_stream(
    assets::AssetManager& assets, core::ResolvedPreparedVideoMotion representation,
    std::string diagnostic_context, Rect content_rect, std::size_t initial_index,
    assets::AssetLease<assets::TextureAsset> initial)
{
    return std::make_shared<PreparedVideoStream>(assets, std::move(representation),
                                                 std::move(diagnostic_context), content_rect,
                                                 initial_index, std::move(initial));
}

std::shared_ptr<WorldVideoStream>
make_placeholder_video_stream(assets::AssetLease<assets::TextureAsset> texture)
{
    return std::make_shared<PlaceholderVideoStream>(std::move(texture));
}

void AssetWorldPresentationResourceResolver::bind_project(const core::CompiledProject& project,
                                                          std::string_view active_locale)
{
    if (active_locale.empty())
        active_locale = project.localization().default_locale;
    WorldPresentationResourceCatalog catalog;
    for (const auto& asset : project.assets()) {
        if (asset.kind == core::compiled::AssetKind::Video) {
            const auto* resolved = project.resolve_asset(asset.id, active_locale);
            catalog.resolved_video_assets.emplace(asset.id.text(),
                                                  resolved ? resolved->id : asset.id);
            catalog.resolved_video_markers.emplace(
                asset.id.text(), project.resolve_video_markers(asset.id, active_locale));
            continue;
        }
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
                                  .sampler = sampler,
                                  .width = resolved->width,
                                  .height = resolved->height});
    }
    catalog.animations = project.animations();
    for (auto& animation : catalog.animations)
        for (auto& motion : animation.motions)
            if (motion.video)
                core::compiled::project_video_markers(
                    motion, project.resolve_video_markers(*motion.video, active_locale));
    catalog.localization =
        std::make_shared<const core::compiled::Localization>(project.localization());
    bind_catalog(std::move(catalog));
    m_text_locale = active_locale;
}

void AssetWorldPresentationResourceResolver::bind_package(
    const core::LoadedCompiledPackage& package, std::string_view active_locale)
{
    bind_project(package.project(), active_locale);
    if (package.shader_materials())
        m_text_materials =
            std::make_shared<const ShaderMaterialProject>(*package.shader_materials());
    for (const auto& prepared : package.prepared_media().videos)
        m_prepared_videos.emplace(prepared.asset.text(), prepared);
    if (package.allow_deferred_videos()) {
        for (const auto& placeholder : package.placeholder_videos())
            m_placeholder_videos.emplace(placeholder.asset.text(), placeholder);
    }
}

void AssetWorldPresentationResourceResolver::install_prepared_video(core::PreparedVideo prepared)
{
    const auto key = prepared.asset.text();
    m_placeholder_videos.erase(key);
    m_prepared_videos.insert_or_assign(key, std::move(prepared));
}

void AssetWorldPresentationResourceResolver::install_placeholder_video(
    core::PlaceholderVideo placeholder)
{
    const auto key = placeholder.asset.text();
    if (m_prepared_videos.contains(key))
        return;
    m_placeholder_videos.insert_or_assign(key, std::move(placeholder));
}

void AssetWorldPresentationResourceResolver::bind_catalog(WorldPresentationResourceCatalog catalog)
{
    m_localization = std::move(catalog.localization);
    m_text_materials = std::move(catalog.text_materials);
    m_text_fonts = std::move(catalog.text_fonts);
    m_text_style_playback = catalog.text_style_playback;
    m_text_locale = m_localization ? m_localization->default_locale : std::string{};
    m_images.clear();
    for (auto& image : catalog.images)
        m_images.emplace(image.asset_id.text(), std::move(image));
    m_animations.clear();
    for (auto& animation : catalog.animations)
        m_animations.emplace(animation.id.text(), std::move(animation));
    m_prepared_videos.clear();
    m_placeholder_videos.clear();
    for (auto& prepared : catalog.prepared_videos)
        m_prepared_videos.emplace(prepared.asset.text(), std::move(prepared));
    m_resolved_video_assets = std::move(catalog.resolved_video_assets);
    m_resolved_video_markers = std::move(catalog.resolved_video_markers);
}

void AssetWorldPresentationResourceResolver::clear()
{
    m_localization.reset();
    m_text_materials.reset();
    m_text_fonts.reset();
    m_text_style_playback = false;
    m_text_locale.clear();
    m_preview_sample_time_ms.reset();
    m_images.clear();
    m_animations.clear();
    m_prepared_videos.clear();
    m_placeholder_videos.clear();
    m_resolved_video_assets.clear();
    m_resolved_video_markers.clear();
}

core::Result<PreparedStageText, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_stage_text(const core::StageText& text,
                                                           std::string_view context)
{
    using Result = core::Result<PreparedStageText, core::Diagnostics>;
    const auto fail = [&](std::string code, std::string message) {
        return Result::failure({diagnostic(std::move(code), std::move(message), context)});
    };
    if (!m_text_shaper)
        return fail("stage.text_renderer_unavailable", "Stage Text requires a text shaper");
    std::string value;
    if (const auto* literal = std::get_if<core::InlineText>(&text.content.source)) {
        value = literal->value;
    } else if (const auto* message = std::get_if<core::MessageRef>(&text.content.source)) {
        if (!m_localization)
            return fail("stage.text_message_unavailable", "Stage Text has no localization catalog");
        const auto realized = core::MessageRealizer(*m_localization)
                                  .realize({message->id, m_text_locale, {}, text.content.markup});
        if (!realized)
            return fail("stage.text_message_unavailable", "Stage Text Message cannot be realized");
        value = realized->text;
    } else {
        return fail("stage.text_source_invalid", "Stage Text cannot execute Lua");
    }
    auto markup = text.content.markup == core::TextMarkup::Plain
                      ? core::escape_rich_text_literal(value)
                      : value;
    if (text.transient_material)
        markup = "[fx=" + text.transient_material->text() + "]" + markup + "[/fx]";
    auto document = core::parse_rich_text(markup, {.static_text = !m_text_style_playback});
    if (!document.diagnostics.empty())
        return Result::failure(std::move(document.diagnostics));
    if (m_text_materials) {
        for (const auto& issue :
             resolve_active_text_material_occurrences(*m_text_materials, document))
            if (issue.severity == MaterialDiagnosticSeverity::Error)
                return fail("stage.text_material_invalid", issue.message);
    } else if (std::ranges::any_of(
                   document.runs, [](const auto& run) { return !run.style.material_id.empty(); })) {
        return fail("stage.text_material_invalid", "Stage Text has no Material catalog");
    }
    const auto& config = m_text_fonts ? m_text_fonts->config : m_assets.font_config();
    ActiveTextLayoutOptions options;
    options.bounds = text.bounds;
    options.language = m_text_locale.empty() ? config.active_locale : m_text_locale;
    options.default_font_alias = config.default_alias;
    options.fallback_font_aliases =
        m_text_fonts ? config.fallback_aliases : m_assets.font_fallback_aliases();
    options.alignment = static_cast<TextAlign>(text.alignment);
    options.wrap = text.wrap == core::StageTextWrap::None        ? TextWrap::NoWrap
                   : text.wrap == core::StageTextWrap::Character ? TextWrap::Character
                                                                 : TextWrap::Word;
    const core::compiled::ResolvedTypography* base = nullptr;
    if (text.style) {
        base = config.named_style(text.style->text());
        if (!base)
            return fail("stage.text_style_unknown",
                        "Unknown Stage Text Style: " + text.style->text());
    } else if (const auto it = config.locale_styles.find(config.active_locale);
               it != config.locale_styles.end()) {
        base = &it->second;
    }
    if (base) {
        const auto style = project_span_style(*base, config.active_text_texture_sources());
        options.default_font_alias = style.font_alias;
        options.default_text_size = style.size;
        options.line_spacing = style.line_spacing;
        options.letter_spacing = style.letter_spacing;
        options.open_type_features = style.open_type_features;
        options.default_color = style.color;
        options.text_style = style.text_style;
        options.material_id = style.material_id;
        options.material_overrides = style.material_overrides;
        options.material_texture_overrides = style.material_texture_overrides;
    }
    std::set<std::string> aliases{options.default_font_alias};
    aliases.insert(options.fallback_font_aliases.begin(), options.fallback_font_aliases.end());
    for (const auto& run : document.runs) {
        if (!run.style.style_id.empty()) {
            const auto* style = config.named_style(run.style.style_id);
            if (!style)
                return fail("stage.text_style_unknown",
                            "Unknown inline Text Style: " + run.style.style_id);
            options.named_styles.emplace(
                run.style.style_id,
                project_span_style(*style, config.active_text_texture_sources()));
            aliases.insert(style->font_family.text());
        }
        if (!run.style.font_alias.empty())
            aliases.insert(run.style.font_alias);
    }
    PreparedStageText prepared;
    prepared.material_resources = std::make_shared<StageTextMaterialResources>();
    std::map<core::AssetId, Vec2> icon_dimensions;
    for (const auto& run : document.runs) {
        if (!run.icon || icon_dimensions.contains(run.icon->asset_id))
            continue;
        const auto& id = run.icon->asset_id;
        const auto image = m_images.find(id.text());
        if (image == m_images.end())
            return fail("stage.text_icon_unavailable",
                        "Missing Stage Text Image Asset: " + id.text());
        auto resource = resolve(id, std::nullopt, context);
        if (!resource)
            return Result::failure(std::move(resource).error());
        auto& visual = resource.value();
        if (!visual.texture_lease || !visual.texture ||
            visual.texture->handle == assets::invalid_typed_asset_handle)
            return fail("stage.text_icon_unavailable", "Missing Stage Text texture: " + id.text());
        // Focused manifests pin the selected physical bytes before resolving
        // Text; their admitted texture supplies the intrinsic extent.
        const auto width = image->second.width.value_or(visual.texture->width);
        const auto height = image->second.height.value_or(visual.texture->height);
        if (!width || !height)
            return fail("stage.text_icon_unavailable",
                        "Missing Stage Text Image dimensions: " + id.text());
        icon_dimensions.emplace(id, Vec2{static_cast<float>(width), static_cast<float>(height)});
        prepared.material_resources->icons.emplace(id, std::move(*visual.texture_lease));
    }
    options.icon_dimensions = [&](const core::AssetId& id) {
        const auto found = icon_dimensions.find(id);
        return found != icon_dimensions.end() ? found->second : Vec2{};
    };
    for (const auto& alias : aliases) {
        if (alias == kSystemFontAlias || alias.empty())
            continue; // The renderer owns the permanent safe system face.
        if (std::ranges::none_of(config.families,
                                 [&](const auto& family) { return family.alias == alias; }))
            return fail("stage.text_font_unknown", "Unknown Stage Text Font Family: " + alias);
        assets::FontAssetRequest request{.alias = alias, .source_path = std::nullopt};
        if (m_text_fonts) {
            const auto found = m_text_fonts->requests.find(alias);
            if (found == m_text_fonts->requests.end())
                return fail("stage.text_font_unavailable",
                            "Missing focused font request: " + alias);
            request = found->second;
        }
        const auto* lease = m_assets.leased_font_on_owner(request, m_lookup_scope);
        if (!lease)
            return fail("stage.text_font_unavailable",
                        "Stage Text Font Family is not resident: " + alias);
        prepared.fonts.push_back(*lease);
    }
    if (m_text_fonts) {
        // Shaping resolves the private candidate aliases; already published
        // layouts retain their original handles and never see this registry.
        const auto remap = [&](std::string& alias) {
            if (const auto found = m_text_fonts->requests.find(alias);
                found != m_text_fonts->requests.end())
                alias = found->second.alias;
        };
        remap(options.default_font_alias);
        for (auto& alias : options.fallback_font_aliases)
            remap(alias);
        for (auto& [_, style] : options.named_styles)
            remap(style.font_alias);
        for (auto& run : document.runs)
            remap(run.style.font_alias);
    }
    auto preview =
        m_text_style_playback ? std::make_shared<PreparedStageText::PreviewPages>() : nullptr;
    const auto page_count = preview ? active_text_page_count(document) : 1u;
    for (std::size_t page = 0; page < page_count; ++page) {
        options.page_index = page;
        auto layout = build_active_text_layout(document, options, m_text_shaper);
        const auto page_document = active_text_document_page(document, page);
        if (!layout.used_shaped_layout && !page_document.plain_text.empty())
            return fail("stage.text_shaping_failed", "Stage Text did not produce a shaped layout");
        for (auto& glyph : layout.glyphs) {
            if (glyph.icon) {
                const auto found = prepared.material_resources->icons.find(glyph.icon->asset_id);
                if (found == prepared.material_resources->icons.end())
                    return fail("stage.text_icon_unavailable",
                                "Stage Text icon was not admitted: " + glyph.icon->asset_id.text());
                const auto& lease = found->second;
                glyph.icon->texture.handle = lease->handle;
                glyph.icon->sampler = lease->sampler;
                continue;
            }
            if (!glyph.has_shaped_glyph || !glyph.shaped_glyph.font ||
                glyph.shaped_glyph.glyph_id == 0)
                return fail("stage.text_glyph_unavailable",
                            "Stage Text contains an unshaped or missing glyph");
        }
        // Padding follows the admitted typography rather than the reveal sample or
        // any custom vertex shader displacement. SDF spread is eight raster pixels;
        // also allow for the renderer's outline, glow and offset shadow envelope.
        for (const auto& glyph : layout.glyphs) {
            if (glyph.icon)
                continue;
            const auto& style = glyph.text_style;
            const auto& shaped = glyph.shaped_glyph;
            const float logical_per_pixel =
                shaped.logical_pixel_size / std::max(shaped.raster_pixel_size, 1.0f);
            const float spread = 8.0f * logical_per_pixel * std::max(1.0f, glyph.scale);
            const float halo = std::max(std::clamp(style.outline_size, 0.0f, 6.0f),
                                        std::clamp(style.glow_radius, 0.0f, 6.0f));
            const float shadow =
                style.shadow.a > 0.0f
                    ? std::max(std::abs(style.shadow_offset.x), std::abs(style.shadow_offset.y)) +
                          1.0f + std::clamp(style.shadow_softness, 0.0f, 6.0f)
                    : 0.0f;
            prepared.effect_padding =
                std::max(prepared.effect_padding, spread + std::max(halo, shadow));
        }
        auto retained = std::make_shared<const ActiveTextLayout>(std::move(layout));
        if (!prepared.layout)
            prepared.layout = retained;
        if (preview) {
            preview->layouts.push_back(std::move(retained));
            preview->pacing.push_back(
                {make_active_text_pacing_plan(page_document),
                 page_document.page_breaks.empty()
                     ? 0.0f
                     : static_cast<float>(page_document.page_breaks.front().delay_ms) / 1000.0f});
        }
    }
    if (!std::isfinite(prepared.effect_padding))
        return fail("stage.text_bounds_invalid", "Stage Text effect padding is not finite");
    if (preview) {
        prepared.preview_pages = std::move(preview);
        prepared.preview_playback.seek(prepared.preview_pages->pacing, 0);
    }
    return Result::success(std::move(prepared));
}

core::DiagnosticResult<std::shared_ptr<const core::PreparedModel>>
AssetWorldPresentationResourceResolver::resolve_animation_library(const core::AssetId& id)
{
    using Result = core::DiagnosticResult<std::shared_ptr<const core::PreparedModel>>;
    const auto path = "project:/" + core::prepared_model_path(id.text());
    const auto* lease = m_assets.leased_model_on_owner({path}, m_lookup_scope);
    if (!lease || !lease->asset().model.animation_only || !lease->asset().model.vrma)
        return Result::failure(
            {"model.clip_unavailable", "Missing mandatory VRMA library: " + path});
    lease->mark_used_on_owner();
    auto pin = std::make_shared<assets::AssetLease<assets::ModelAsset>>(*lease);
    return Result::success(std::shared_ptr<const core::PreparedModel>(pin, &pin->asset().model));
}

core::Result<PreparedStageModel, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_model(const core::Model& model)
{
    using Result = core::Result<PreparedStageModel, core::Diagnostics>;
    const auto path = "project:/" + core::prepared_model_path(model.asset.text());
    const auto* lease = m_assets.leased_model_on_owner({path}, m_lookup_scope);
    if (!lease)
        return Result::failure(
            {{"model.geometry_missing", "Missing mandatory Model geometry: " + path}});
    lease->mark_used_on_owner();
    PreparedStageModel resource{*lease, {}};
    resource.overrides = model.material_overrides;
    for (auto& [slot, pipeline] : resource.overrides) {
        if (!pipeline.application)
            continue;
        const auto& app = *pipeline.application;
        auto resolved = resolve_world_mesh(std::nullopt, app.material, "Model material slot");
        if (!resolved)
            return Result::failure(std::move(resolved).error());
        if (!resolved.value().material_lease)
            return Result::failure(
                {{"model.material_missing", "Model slot Material lease missing."}});
        PreparedModelSlotMaterial prepared{app, *resolved.value().material_lease, {}, {}};
        const auto* definition = prepared.material.asset().definition;
        if (definition) {
            if (!pipeline.alpha_mode && definition->alpha_mode_authored)
                pipeline.alpha_mode = static_cast<core::ModelAlphaMode>(definition->alpha_mode);
            if (!pipeline.alpha_cutoff && definition->alpha_cutoff_authored)
                pipeline.alpha_cutoff = definition->alpha_cutoff;
            if (!pipeline.double_sided && definition->double_sided_authored)
                pipeline.double_sided = definition->double_sided;
        }
        for (const auto& texture : app.textures) {
            auto image = resolve(texture.source, std::nullopt, "Model material texture");
            if (!image)
                return Result::failure(std::move(image).error());
            if (!image.value().texture || !image.value().texture_lease)
                return Result::failure(
                    {{"model.texture_missing", "Model Material texture lease missing."}});
            prepared.texture_bindings.push_back(
                {texture.name, image.value().texture->path, image.value().texture->sampler});
            prepared.texture_leases.push_back(*image.value().texture_lease);
        }
        resource.materials.emplace(slot, std::move(prepared));
    }
    assets::ModelTextureDemand demand{model.occurrence, {}};
    for (const auto& [slot, id] : model.textures) {
        resource.linked_textures.insert(slot);
        const auto found = m_images.find(id.text());
        if (found == m_images.end())
            return Result::failure(
                {{"model.texture_missing", "Unknown Model Image: " + id.text()}});
        demand.images.emplace(slot, assets::TextureAssetRequest{.path = found->second.logical_path,
                                                                .sampler = found->second.sampler});
    }
    auto requests = assets::model_texture_requests(lease->asset(), demand);
    if (!requests)
        return Result::failure({requests.error()});
    for (const auto& [index, request] : requests.value()) {
        const auto* texture = m_assets.leased_texture_on_owner(request, m_lookup_scope);
        if (!texture)
            return Result::failure(
                {{"model.texture_missing", "Missing mandatory Model texture: " + request.path}});
        texture->mark_used_on_owner();
        resource.textures.emplace(index, *texture);
    }
    return Result::success(std::move(resource));
}

core::Result<WorldPreparedVisual, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve(std::optional<core::AssetId> asset,
                                                std::optional<core::MaterialId> material,
                                                std::string_view context)
{
    return resolve_with_role(std::move(asset), std::move(material), context, ShaderRole::Engine2D);
}

core::Result<WorldPreparedVisual, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_world_mesh(std::optional<core::AssetId> asset,
                                                           std::optional<core::MaterialId> material,
                                                           std::string_view context)
{
    return resolve_with_role(std::move(asset), std::move(material), context, ShaderRole::Engine3D);
}

core::Result<WorldPreparedVisual, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_postprocess(core::MaterialId material,
                                                            std::string_view context)
{
    return resolve_with_role(std::nullopt, std::move(material), context, ShaderRole::Postprocess);
}

core::Result<WorldPreparedVisual, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_simulation(core::MaterialId material,
                                                           std::string_view context,
                                                           ShaderRole role)
{
    return resolve_with_role(std::nullopt, std::move(material), context, role);
}

core::Result<WorldPreparedVisual, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_with_role(std::optional<core::AssetId> asset,
                                                          std::optional<core::MaterialId> material,
                                                          std::string_view context, ShaderRole role)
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
        if (definition == nullptr || definition->role != role) {
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure({diagnostic(
                "presentation.world_material_role_invalid",
                std::string(role == ShaderRole::Postprocess
                                ? "Stage output material must declare the postprocess role: "
                            : role == ShaderRole::Simulation
                                ? "Simulation Surface material must declare the simulation role: "
                            : role == ShaderRole::ParticleProcess
                                ? "Particle Emitter processMaterial must declare the "
                                  "particle-process role: "
                            : role == ShaderRole::ParticleDraw
                                ? "Particle Emitter drawMaterial must declare the particle-draw "
                                  "role: "
                            : role == ShaderRole::Engine3D
                                ? "World Mesh material must declare the engine-3d role: "
                                : "World presentation material must declare the engine-2d role: ") +
                    material->text(),
                context)});
        }
        result.material = MaterialId(material->text());
        result.material_lease = *lease;
    }
    return core::Result<WorldPreparedVisual, core::Diagnostics>::success(std::move(result));
}

core::Result<WorldPreparedVisual, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_region_mask(const core::AssetId& asset,
                                                            std::string_view context)
{
    using Result = core::Result<WorldPreparedVisual, core::Diagnostics>;
    const auto found = m_images.find(asset.text());
    if (found == m_images.end())
        return Result::failure({diagnostic("stage.region_mask_unresolved",
                                           "Unknown Input Region mask: " + asset.text(), context)});
    const assets::TextureAssetRequest request{.path = found->second.logical_path,
                                              .sampler = found->second.sampler,
                                              .retain_region_mask_coverage = true};
    const auto* lease = m_assets.leased_texture_on_owner(request, m_lookup_scope);
    if (!lease || !lease->asset().region_mask_coverage ||
        !lease->asset().region_mask_coverage->valid())
        return Result::failure({diagnostic(
            "stage.region_mask_missing",
            "Mandatory Input Region mask coverage is not resident: " + asset.text(), context)});
    lease->mark_used_on_owner();
    WorldPreparedVisual result;
    result.texture = lease->asset();
    result.texture_lease = *lease;
    return Result::success(std::move(result));
}

core::Result<PreparedRegionHighlight, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_region_highlight(
    const std::optional<core::InputRegionMaskDependency>& mask,
    const core::compiled::HotspotHighlight& highlight, std::string_view context)
{
    using Result = core::Result<PreparedRegionHighlight, core::Diagnostics>;
    std::optional<assets::AssetLease<assets::TextureAsset>> mask_lease;
    if (mask) {
        const auto found = m_images.find(mask->asset.text());
        if (found == m_images.end())
            return Result::failure(
                {diagnostic("stage.region_highlight_missing",
                            "Unknown Input Region mask: " + mask->asset.text(), context)});
        const assets::TextureAssetRequest request{.path = found->second.logical_path,
                                                  .sampler = MaterialTextureSampler::ClampNearest,
                                                  .region_highlight = mask->selection};
        const auto* lease = m_assets.leased_texture_on_owner(request, m_lookup_scope);
        if (!lease || lease->asset().region_highlight != mask->selection ||
            lease->asset().handle == assets::invalid_typed_asset_handle || !lease->asset().width ||
            !lease->asset().height)
            return Result::failure({diagnostic(
                "stage.region_highlight_missing",
                "Exact highlight mask is not resident: " + mask->asset.text(), context)});
        lease->mark_used_on_owner();
        mask_lease = *lease;
    }
    MaterialId material{std::string(builtin_hotspot_custom_material_id)};
    std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease;
    if (const auto* authored = std::get_if<core::compiled::MaterialHotspotHighlight>(&highlight)) {
        const auto* resolved = m_assets.leased_material_on_owner(
            assets::MaterialAssetRequest{.id = authored->material.text()}, m_lookup_scope);
        if (!resolved || !resolved->asset().definition ||
            resolved->asset().definition->role != ShaderRole::HotspotOverlay)
            return Result::failure({diagnostic(
                "stage.region_highlight_material_missing",
                "HotspotOverlay Material is not resident: " + authored->material.text(), context)});
        const auto* shader =
            m_text_materials ? find_shader(*m_text_materials, resolved->asset().definition->shader)
                             : nullptr;
        if (!shader || std::ranges::none_of(shader->samplers, [](const auto& sampler) {
                return sampler.name == "s_hotspotMask" && sampler.stage == 1 &&
                       sampler.binding == ShaderSamplerSemantic::EngineHotspotMask;
            }))
            return Result::failure(
                {diagnostic("stage.region_highlight_mask_sampler_missing",
                            "Overlay shader must declare the stage-1 mask sampler", context)});
        resolved->mark_used_on_owner();
        material = MaterialId(authored->material.text());
        material_lease = *resolved;
    }
    PreparedRegionHighlight result{
        std::move(material), std::move(material_lease), std::move(mask_lease), {}, {}};
    if (const auto* authored = std::get_if<core::compiled::MaterialHotspotHighlight>(&highlight)) {
        for (const auto& texture : authored->material_textures) {
            auto resolved = resolve(texture.source, std::nullopt, context);
            if (!resolved)
                return Result::failure(std::move(resolved).error());
            if (!resolved.value().texture || !resolved.value().texture_lease)
                return Result::failure(
                    {diagnostic("stage.region_highlight_texture_missing",
                                "Overlay Material texture is not resident", context)});
            result.texture_bindings.push_back(
                {texture.name, resolved.value().texture->path, resolved.value().texture->sampler});
            result.texture_leases.push_back(*resolved.value().texture_lease);
        }
    }
    return Result::success(std::move(result));
}

core::Result<WorldPreparedVisual, core::Diagnostics>
AssetWorldPresentationResourceResolver::resolve_visual(const core::compiled::Visual& visual,
                                                       std::optional<core::MaterialId> material,
                                                       std::string_view context)
{
    if (const auto* image = std::get_if<core::compiled::ImageVisual>(&visual))
        return resolve(image->image, material, context);

    const auto realize_video = [&](WorldPreparedVisual result,
                                   const core::ResolvedPreparedVideoMotion* prepared_video,
                                   std::uint64_t duration, const core::MotionPlaybackPolicy& policy,
                                   bool autoplay, const std::string& source, Rect content_rect) {
        result.video_content_rect = content_rect;
        result.is_placeholder_video = prepared_video->is_placeholder;
        result.animation_key += ":video:" + prepared_video->content_hash;
        if (prepared_video->filtering == core::compiled::VideoFiltering::Nearest)
            result.animation_key += ":filter:nearest";
        if (prepared_video->alpha_webp)
            result.animation_key += ":alpha:" + prepared_video->alpha_webp->content_hash;
        else if (prepared_video->static_image_mask_path)
            result.animation_key += ":static-mask:" + *prepared_video->static_image_mask_path;
        else
            result.animation_key += ":opaque";
        const auto seed_phase =
            autoplay && m_preview_sample_time_ms
                ? core::raster_motion_phase(policy, duration, result.motion_loop_ms,
                                            result.motion_initial_ms,
                                            std::chrono::milliseconds(*m_preview_sample_time_ms))
                : static_cast<long double>(result.motion_initial_ms);
        const auto initial_index =
            core::prepared_video_frame_at(*prepared_video, static_cast<std::uint64_t>(seed_phase));
        result.animation_frames.reserve(prepared_video->frames.size());
        const auto logical_path = prepared_video->is_placeholder
                                      ? ("placeholder://" + source)
                                      : ("project:/" + prepared_video->browser_video.path);
        for (std::size_t index = 0; index < prepared_video->frames.size(); ++index) {
            const auto& frame = prepared_video->frames[index];
            result.animation_key += ":" + std::to_string(frame.source_time_ms) + ":" +
                                    std::to_string(frame.logical_duration_ms);
            if (index != initial_index) {
                result.animation_frames.push_back({frame.logical_duration_ms, {}, std::nullopt});
                continue;
            }
            const assets::TextureAssetRequest request =
                prepared_video->is_placeholder
                    ? assets::TextureAssetRequest{.path = "",
                                                  .sampler = MaterialTextureSampler::ClampLinear}
                    : assets::prepared_video_texture_request(*prepared_video, index);
            const auto* lease = m_assets.leased_texture_on_owner(request, m_lookup_scope);
            if (lease == nullptr)
                return core::Result<WorldPreparedVisual, core::Diagnostics>::failure({diagnostic(
                    "presentation.world_video_frame_lease_missing",
                    "Prepared video Animation frame is not resident: " + logical_path + " (" +
                        m_assets.describe_texture_lease_lookup_on_owner(request, m_lookup_scope) +
                        ")",
                    std::string(context) + "/frame/" + std::to_string(index))});
            lease->mark_used_on_owner();
            result.animation_frames.push_back({frame.logical_duration_ms, lease->asset(), *lease});
            result.texture = lease->asset();
            result.texture_lease = *lease;
            result.video_stream =
                prepared_video->is_placeholder
                    ? make_placeholder_video_stream(*lease)
                    : std::make_shared<PreparedVideoStream>(m_assets, *prepared_video, source,
                                                            content_rect, initial_index, *lease);
        }
        return core::Result<WorldPreparedVisual, core::Diagnostics>::success(std::move(result));
    };
    if (const auto* video = std::get_if<core::compiled::VideoVisual>(&visual)) {
        auto id = video->video.text();
        if (const auto mapped = m_resolved_video_assets.find(id);
            mapped != m_resolved_video_assets.end())
            id = mapped->second.text();
        const auto found = m_prepared_videos.find(id);
        const auto placeholder = found == m_prepared_videos.end() ? m_placeholder_videos.find(id)
                                                                  : m_placeholder_videos.end();
        auto resolved =
            found != m_prepared_videos.end()
                ? core::resolve_direct_video_motion(found->second, *video)
                : (placeholder != m_placeholder_videos.end()
                       ? core::resolve_direct_placeholder_video_motion(placeholder->second, *video)
                       : std::nullopt);
        if (resolved && !resolved->is_placeholder &&
            video->transparency.mode == core::compiled::VideoTransparencyMode::ExternalMask &&
            video->transparency.mask) {
            auto mask_id = video->transparency.mask->text();
            if (const auto mapped = m_resolved_video_assets.find(mask_id);
                mapped != m_resolved_video_assets.end())
                mask_id = mapped->second.text();
            if (const auto mask_video = m_prepared_videos.find(mask_id);
                mask_video != m_prepared_videos.end()) {
                if (const auto error = core::validate_video_mask_timeline(
                        found->second, mask_video->second, *video))
                    return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
                        {diagnostic("presentation.video_mask_timeline_mismatch", *error, context)});
                if (!mask_video->second.mask_alpha_webp)
                    return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
                        {diagnostic("presentation.video_mask_unavailable",
                                    "External mask Video Asset '" + mask_id +
                                        "' is missing its prepared grayscale mask sidecar.",
                                    context)});
                resolved->alpha_webp = mask_video->second.mask_alpha_webp;
                resolved->alpha_source_duration_ms =
                    core::prepared_video_duration_ms(mask_video->second);
            } else if (const auto mask_image = m_images.find(video->transparency.mask->text());
                       mask_image != m_images.end()) {
                resolved->static_image_mask_path = mask_image->second.logical_path;
            } else {
                return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
                    {diagnostic("presentation.video_mask_unresolved",
                                "External video mask Asset '" + video->transparency.mask->text() +
                                    "' is not available in the presentation catalog.",
                                context)});
            }
        }
        const auto duration = resolved ? core::prepared_video_duration_ms(*resolved) : std::nullopt;
        if (!duration)
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
                {diagnostic("presentation.world_video_representation_unresolved",
                            "No playable prepared video for " + id, context)});
        auto prepared = resolve(std::nullopt, material, context);
        if (!prepared)
            return prepared;
        auto& result = *prepared.value_if();
        result.logical_size = Size{static_cast<float>(resolved->browser_video.width),
                                   static_cast<float>(resolved->browser_video.height)};
        result.animation_key = "video:" + id;
        result.motion_policy = video->policy();
        if (const auto markers = m_resolved_video_markers.find(video->video.text());
            markers != m_resolved_video_markers.end()) {
            const std::uint64_t end_ms = video->end_ms.value_or(video->start_ms + *duration);
            for (const auto& marker : markers->second) {
                if (marker.time_ms >= video->start_ms && marker.time_ms <= end_ms) {
                    result.motion_markers.push_back(
                        {.id = marker.id, .time_ms = marker.time_ms - video->start_ms});
                }
            }
        }
        return realize_video(std::move(result), &*resolved, *duration, video->policy(),
                             video->autoplay, id, Rect{0, 0, 1, 1});
    }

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
    std::optional<core::ResolvedPreparedVideoMotion> prepared_video;
    std::optional<std::uint64_t> prepared_video_duration;
    if (motion->kind == core::compiled::AnimationMotionKind::Video) {
        if (!motion->video)
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
                {diagnostic("presentation.world_video_representation_unresolved",
                            "World presentation video Animation has no Video Asset: " +
                                selection.animation.text() + "/" + motion_id.text(),
                            context)});
        std::string physical_id = motion->video->text();
        if (const auto mapped = m_resolved_video_assets.find(physical_id);
            mapped != m_resolved_video_assets.end())
            physical_id = mapped->second.text();
        const auto prepared = m_prepared_videos.find(physical_id);
        const auto placeholder = prepared == m_prepared_videos.end()
                                     ? m_placeholder_videos.find(physical_id)
                                     : m_placeholder_videos.end();
        if (prepared == m_prepared_videos.end() && placeholder == m_placeholder_videos.end())
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
                {diagnostic("presentation.world_video_representation_unresolved",
                            "World presentation video Animation has no prepared representation: " +
                                selection.animation.text() + "/" + motion_id.text(),
                            context)});
        prepared_video =
            prepared != m_prepared_videos.end()
                ? core::resolve_prepared_video_motion(prepared->second, motion->source_range,
                                                      motion->frame_sampling)
                : core::resolve_placeholder_video_motion(placeholder->second, motion->source_range,
                                                         motion->frame_sampling);
        if (!prepared_video)
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
                {diagnostic("presentation.world_video_duration_invalid",
                            "Prepared video Animation timing is invalid.", context)});
        prepared_video_duration = core::prepared_video_duration_ms(*prepared_video);
        if (!prepared_video_duration)
            return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
                {diagnostic("presentation.world_video_duration_invalid",
                            "Prepared video Animation duration overflows.", context)});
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
    for (const auto& candidate : resource->second.motions)
        for (const auto& frame : candidate.frames)
            if (std::ranges::find(result.animation_images, frame.image) ==
                result.animation_images.end())
                result.animation_images.push_back(frame.image);
    result.motion_policy = selection.playback;
    result.motion_initial_ms = *initial;
    result.motion_loop_ms =
        core::compiled::motion_loop_times(*motion, policy, prepared_video_duration);
    result.motion_markers = motion->markers;
    if (prepared_video) {
        const auto fit = core::prepared_video_content_rect(
            resource->second.canvas.width, resource->second.canvas.height,
            prepared_video->browser_video.width, prepared_video->browser_video.height);
        return realize_video(std::move(result), &*prepared_video, *prepared_video_duration, policy,
                             true, selection.animation.text(),
                             Rect{fit[0], fit[1], fit[2], fit[3]});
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
            result.animation_frames.push_back({frame.duration_ms, *prepared.texture,
                                               std::move(prepared.texture_lease), frame.image});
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
        for (const auto& texture : authored->material_textures) {
            const auto image = m_images.find(texture.source.text());
            if (image != m_images.end())
                result.texture_samplers.emplace(texture.name, image->second.sampler);
        }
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

} // namespace noveltea
