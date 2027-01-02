#include "noveltea/assets/structured_prefetch.hpp"
#include "noveltea/core/video_motion_markers.hpp"
#include "noveltea/assets/prepared_video_texture.hpp"

#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/prepared_model_paths.hpp"
#include "noveltea/core/feature_contract_graph.hpp"
#include "noveltea/core/message_realization.hpp"
#include "noveltea/core/rich_text.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace noveltea::assets {
namespace {

using DependencyDescriptorList = std::vector<StructuredAssetRequestDescriptor>;
using CacheIdentity = std::pair<std::string, std::uint64_t>;
constexpr std::size_t prefetch_plan_structural_ceiling = 4096;

struct PrefetchCostEstimate {
    ResidencyCost cost;
    PrefetchCostEstimateKind kind = PrefetchCostEstimateKind::Conservative;
};

[[nodiscard]] std::uint64_t saturating_multiply(std::uint64_t left, std::uint64_t right) noexcept
{
    if (left == 0 || right == 0)
        return 0;
    if (left > std::numeric_limits<std::uint64_t>::max() / right)
        return std::numeric_limits<std::uint64_t>::max();
    return left * right;
}

[[nodiscard]] std::uint64_t saturating_add(std::uint64_t left, std::uint64_t right) noexcept
{
    if (left > std::numeric_limits<std::uint64_t>::max() - right)
        return std::numeric_limits<std::uint64_t>::max();
    return left + right;
}

[[nodiscard]] std::string package_relative_path(std::string_view path)
{
    if (path.starts_with("project:/"))
        return std::string(path.substr(9));
    return std::string(path);
}

[[nodiscard]] CacheIdentity identity_of(const AssetCacheKey& key)
{
    return {key.stable_identity, key.source_generation.value};
}

[[nodiscard]] std::string logical_project_path(std::string_view path)
{
    return path.find(":/") == std::string_view::npos ? "project:/" + std::string(path)
                                                     : std::string(path);
}

void add_diagnostic(core::Diagnostics& diagnostics, std::string code, std::string message,
                    core::ErrorSeverity severity = core::ErrorSeverity::Warning)
{
    diagnostics.push_back(
        {.code = std::move(code), .message = std::move(message), .severity = severity});
}

[[nodiscard]] bool is_builtin_runtime_layout(const core::LayoutId& id) noexcept
{
    return id.text() == core::compiled::builtin_inventory_layout_id ||
           id.text() == core::compiled::builtin_verb_menu_layout_id;
}

struct SeenDescriptorState {
    bool retain_alpha_coverage = false;
};

[[nodiscard]] bool
descriptor_retain_alpha_coverage(const StructuredAssetRequestDescriptor& descriptor) noexcept
{
    const auto* texture = std::get_if<TextureAssetRequest>(&descriptor.request);
    return texture != nullptr && texture->retain_alpha_coverage;
}

class DescriptorAccumulator {
public:
    explicit DescriptorAccumulator(
        std::map<CacheIdentity, SeenDescriptorState>* shared_seen = nullptr)
        : m_seen(shared_seen == nullptr ? &m_owned_seen : shared_seen)
    {
    }

    void add(const StructuredAssetRequestDescriptor& descriptor)
    {
        if (!descriptor.cache_key.valid())
            return;
        const auto identity = identity_of(descriptor.cache_key);
        const bool incoming_alpha = descriptor_retain_alpha_coverage(descriptor);
        const auto [seen, inserted] = m_seen->try_emplace(
            identity, SeenDescriptorState{.retain_alpha_coverage = incoming_alpha});
        if (inserted) {
            m_local.emplace(identity, m_descriptors.size());
            m_descriptors.push_back(descriptor);
            return;
        }
        const auto local = m_local.find(identity);
        if (local == m_local.end()) {
            if (!incoming_alpha || seen->second.retain_alpha_coverage)
                return;
            seen->second.retain_alpha_coverage = true;
            m_local.emplace(identity, m_descriptors.size());
            m_descriptors.push_back(descriptor);
            return;
        }
        auto* existing = std::get_if<TextureAssetRequest>(&m_descriptors[local->second].request);
        const auto* incoming = std::get_if<TextureAssetRequest>(&descriptor.request);
        if (existing != nullptr && incoming != nullptr) {
            existing->retain_alpha_coverage |= incoming->retain_alpha_coverage;
            seen->second.retain_alpha_coverage |= incoming->retain_alpha_coverage;
        }
    }

    void add(const DependencyDescriptorList& descriptors)
    {
        for (const auto& descriptor : descriptors)
            add(descriptor);
    }

    void add_deferred_video(const core::AssetId& id) { m_deferred_videos.insert(id); }

    [[nodiscard]] std::set<core::AssetId> take_deferred_videos() noexcept
    {
        return std::move(m_deferred_videos);
    }

    [[nodiscard]] DependencyDescriptorList take() { return std::move(m_descriptors); }

private:
    std::map<CacheIdentity, SeenDescriptorState> m_owned_seen;
    std::map<CacheIdentity, SeenDescriptorState>* m_seen;
    std::map<CacheIdentity, std::size_t> m_local;
    DependencyDescriptorList m_descriptors;
    std::set<core::AssetId> m_deferred_videos;
};

[[nodiscard]] MaterialTextureSampler image_sampler(core::compiled::ImageSampling sampling) noexcept
{
    return sampling == core::compiled::ImageSampling::Nearest ? MaterialTextureSampler::ClampNearest
                                                              : MaterialTextureSampler::ClampLinear;
}

[[nodiscard]] AudioClipKind audio_kind(core::compiled::AudioPurpose channel) noexcept
{
    switch (channel) {
    case core::compiled::AudioPurpose::SoundEffect:
        return AudioClipKind::Sfx;
    case core::compiled::AudioPurpose::Music:
        return AudioClipKind::Music;
    case core::compiled::AudioPurpose::Voice:
        return AudioClipKind::Voice;
    case core::compiled::AudioPurpose::Ambience:
        return AudioClipKind::Ambience;
    case core::compiled::AudioPurpose::UiSound:
        return AudioClipKind::Sfx;
    }
    return AudioClipKind::Auto;
}

[[nodiscard]] StructuredAssetRequestDescriptor
font_descriptor(const core::compiled::AssetResource& asset, AssetSourceGeneration generation)
{
    FontAssetRequest request{.alias = asset.id.text(),
                             .source_path = std::nullopt,
                             .style = TextFontRegular,
                             .language = "und",
                             .size = 0.0f};
    return {.request = request, .cache_key = make_font_cache_key(request, generation)};
}

[[nodiscard]] StructuredAssetRequestDescriptor
texture_descriptor(const core::compiled::AssetResource& asset, AssetSourceGeneration generation)
{
    assert(asset.kind == core::compiled::AssetKind::Image && asset.sampling.has_value());
    TextureAssetRequest request{.path = logical_project_path(asset.path),
                                .sampler = image_sampler(*asset.sampling)};
    return {.request = request, .cache_key = make_texture_cache_key(request, generation)};
}

[[nodiscard]] StructuredAssetRequestDescriptor
texture_descriptor(const core::compiled::AssetResource& asset, AssetSourceGeneration generation,
                   bool retain_alpha_coverage)
{
    auto descriptor = texture_descriptor(asset, generation);
    std::get<TextureAssetRequest>(descriptor.request).retain_alpha_coverage = retain_alpha_coverage;
    return descriptor;
}

[[nodiscard]] StructuredAssetRequestDescriptor
hotspot_mask_descriptor(HotspotMaskAssetRequest request, AssetSourceGeneration generation)
{
    const auto key = make_hotspot_mask_cache_key(request, generation);
    return {.request = std::move(request), .cache_key = key};
}

[[nodiscard]] StructuredAssetRequestDescriptor
audio_descriptor(const core::compiled::AssetResource& asset, core::compiled::AudioPurpose channel,
                 AssetSourceGeneration generation)
{
    AudioAssetRequest request{.path = logical_project_path(asset.path),
                              .mode = AudioLoadMode::Auto,
                              .kind = audio_kind(channel)};
    return {.request = request, .cache_key = make_audio_cache_key(request, generation)};
}

[[nodiscard]] bool static_package_texture(std::string_view source) noexcept
{
    return source.starts_with("project:/") || source.starts_with("system:/");
}

} // namespace

struct StructuredAssetDependencyIndex::Impl {
    struct MaterialDependencies {
        DependencyDescriptorList descriptors;
        core::Diagnostics diagnostics;
    };

    struct LayoutDependencies {
        DependencyDescriptorList descriptors;
        core::Diagnostics diagnostics;
    };

    const core::LoadedCompiledPackage* package = nullptr;
    bool allow_deferred_videos = false;
    AssetSourceGeneration source_generation;
    std::string renderer_variant;
    std::string active_locale;
    std::optional<std::string> voice_locale;
    core::Diagnostics configuration_diagnostics;
    core::Diagnostics diagnostics;
    std::unordered_map<std::string, std::uint64_t> package_entry_sizes;
    std::unordered_map<std::string, const core::compiled::AssetResource*> assets_by_logical_path;

    std::unordered_map<core::AssetId, const core::compiled::AssetResource*> assets;
    std::unordered_map<core::AnimationId, const core::compiled::AnimationResource*> animations;
    std::unordered_map<core::AssetId, const core::PreparedVideo*> prepared_videos;
    std::unordered_map<core::AssetId, const core::PlaceholderVideo*> placeholder_videos;
    std::unordered_map<core::LayoutId, const core::compiled::LayoutResource*> layouts;
    std::unordered_map<core::CharacterId, const core::compiled::CharacterDefinition*> characters;
    std::unordered_map<core::RoomId, const core::compiled::RoomDefinition*> rooms;
    std::unordered_map<core::InteractableInstanceId, const core::compiled::InteractableDefinition*>
        interactables;
    std::unordered_map<std::string, MaterialDependencies> material_dependencies;
    std::unordered_map<core::LayoutId, LayoutDependencies> layout_dependencies;
    std::unordered_map<core::RoomId, std::vector<const core::compiled::CharacterDefinition*>>
        initial_characters_by_room;
    struct InitialInteractable {
        core::InteractableInstanceId instance;
        const core::compiled::InteractableDefinition* definition;
        const core::compiled::InteractableInstanceDeclaration* declaration;
    };
    std::unordered_map<core::RoomId, std::vector<InitialInteractable>>
        initial_interactables_by_room;

    [[nodiscard]] const core::compiled::AssetResource* find_asset(const core::AssetId& id) const
    {
        const auto found = assets.find(id);
        return found == assets.end() ? nullptr : found->second;
    }

    [[nodiscard]] std::optional<std::uint64_t> package_entry_size(std::string_view path) const
    {
        const auto found = package_entry_sizes.find(package_relative_path(path));
        return found == package_entry_sizes.end() ? std::nullopt
                                                  : std::optional<std::uint64_t>{found->second};
    }

    [[nodiscard]] PrefetchCostEstimate
    estimate_cost(const StructuredAssetRequestDescriptor& descriptor) const
    {
        PrefetchCostEstimate estimate;
        std::visit(
            [&](const auto& request) {
                using T = std::decay_t<decltype(request)>;
                if constexpr (std::is_same_v<T, TextureAssetRequest>) {
                    if (const auto size = package_entry_size(request.path))
                        estimate.cost.source_bytes = *size;
                    const auto asset = assets_by_logical_path.find(request.path);
                    if (asset != assets_by_logical_path.end() && asset->second->width &&
                        asset->second->height) {
                        const auto pixels =
                            saturating_multiply(*asset->second->width, *asset->second->height);
                        estimate.cost.gpu_bytes =
                            request.region_highlight ? pixels : saturating_multiply(pixels, 4);
                        if (request.retain_alpha_coverage)
                            estimate.cost.prepared_cpu_bytes = saturating_add(
                                pixels, RasterCoverageIndex::estimate_bytes(
                                            *asset->second->width, *asset->second->height, false));
                        if (request.retain_region_mask_coverage)
                            estimate.cost.prepared_cpu_bytes = saturating_add(
                                estimate.cost.prepared_cpu_bytes,
                                saturating_add(
                                    saturating_add(saturating_multiply(pixels, 3u), 256u),
                                    RasterCoverageIndex::estimate_bytes(
                                        *asset->second->width, *asset->second->height, true)));
                        estimate.kind = PrefetchCostEstimateKind::Metadata;
                    } else {
                        // Unknown image dimensions must not force decode merely to price
                        // speculation. A 2048x2048 RGBA surface is deliberately conservative.
                        estimate.cost.gpu_bytes =
                            (request.region_highlight ? 4u : 16u) * 1024u * 1024u;
                        if (request.retain_alpha_coverage)
                            estimate.cost.prepared_cpu_bytes =
                                4u * 1024u * 1024u +
                                RasterCoverageIndex::estimate_bytes(2048, 2048, false);
                        if (request.retain_region_mask_coverage)
                            estimate.cost.prepared_cpu_bytes = saturating_add(
                                estimate.cost.prepared_cpu_bytes,
                                12u * 1024u * 1024u + 256u +
                                    RasterCoverageIndex::estimate_bytes(2048, 2048, true));
                    }
                } else if constexpr (std::is_same_v<T, ModelAssetRequest>) {
                    // Geometry and retained CPU catalogue are bounded by the
                    // prepared bytes; the loader reserves exact costs before upload.
                    const auto size =
                        package_entry_size(request.path).value_or(16u * 1024u * 1024u);
                    estimate.cost.prepared_cpu_bytes = saturating_multiply(size, 2u);
                    estimate.cost.gpu_bytes = size;
                } else if constexpr (std::is_same_v<T, HotspotMaskAssetRequest>) {
                    if (request.width != 0 && request.height != 0) {
                        estimate.cost.prepared_cpu_bytes =
                            saturating_multiply(request.width, request.height);
                        estimate.kind = PrefetchCostEstimateKind::Metadata;
                    } else {
                        estimate.cost.prepared_cpu_bytes = 1024u * 1024u;
                    }
                } else if constexpr (std::is_same_v<T, AudioAssetRequest>) {
                    if (const auto size = package_entry_size(request.path))
                        estimate.cost.source_bytes = *size;
                    if (request.mode == AudioLoadMode::Stream ||
                        request.kind == AudioClipKind::Music ||
                        request.kind == AudioClipKind::Ambience) {
                        estimate.cost.audio_bytes = 768'000;
                        estimate.kind = PrefetchCostEstimateKind::Metadata;
                    } else if (const auto size = package_entry_size(request.path)) {
                        estimate.cost.audio_bytes =
                            std::max<std::uint64_t>(1024u * 1024u, saturating_multiply(*size, 8));
                    } else {
                        estimate.cost.audio_bytes = 8u * 1024u * 1024u;
                    }
                } else if constexpr (std::is_same_v<T, FontAssetRequest>) {
                    estimate.cost.prepared_cpu_bytes = 2u * 1024u * 1024u;
                } else if constexpr (std::is_same_v<T, ShaderProgramAssetRequest>) {
                    estimate.cost.prepared_cpu_bytes = 512u * 1024u;
                    if (const auto vertex = package_entry_size(request.resolution.key.vertex_path))
                        estimate.cost.source_bytes = *vertex;
                    if (const auto fragment =
                            package_entry_size(request.resolution.key.fragment_path))
                        estimate.cost.source_bytes =
                            saturating_add(estimate.cost.source_bytes, *fragment);
                } else if constexpr (std::is_same_v<T, MaterialAssetRequest>) {
                    estimate.cost.prepared_cpu_bytes = 64u * 1024u;
                }
            },
            descriptor.request);
        return estimate;
    }

    void append_asset(DescriptorAccumulator& output, const core::AssetId& id,
                      core::compiled::AssetKind expected, core::Diagnostics& collection_diagnostics,
                      std::string_view context, bool retain_alpha_coverage = false,
                      bool retain_region_mask_coverage = false) const
    {
        const auto* asset = find_asset(id);
        if (asset == nullptr) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_asset",
                           std::string(context) + " references missing asset '" + id.text() + "'");
            return;
        }
        if (asset->kind != expected) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_asset_kind_mismatch",
                           std::string(context) + " expects asset '" + id.text() +
                               "' to have the required typed kind");
            return;
        }
        if (expected == core::compiled::AssetKind::Image) {
            auto descriptor = texture_descriptor(*asset, source_generation, retain_alpha_coverage);
            auto& request = std::get<TextureAssetRequest>(descriptor.request);
            request.retain_region_mask_coverage = retain_region_mask_coverage;
            descriptor.cache_key = make_texture_cache_key(request, source_generation);
            output.add(descriptor);
        } else if (expected == core::compiled::AssetKind::Font)
            output.add(font_descriptor(*asset, source_generation));
        else if (expected == core::compiled::AssetKind::Model) {
            ModelAssetRequest request{.path = logical_project_path(asset->path)};
            output.add({.request = request,
                        .cache_key = make_model_cache_key(request, source_generation)});
        }
    }

    void append_audio(DescriptorAccumulator& output, const core::AssetId& id,
                      core::compiled::AudioPurpose channel,
                      core::Diagnostics& collection_diagnostics, std::string_view context) const
    {
        const auto* resolved =
            package->project().resolve_audio_asset(id, channel, active_locale, voice_locale);
        const auto* asset = resolved ? package->resources().find_asset(resolved->id) : nullptr;
        if (asset == nullptr) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_audio",
                           std::string(context) + " references missing audio asset '" + id.text() +
                               "'");
            return;
        }
        if (asset->kind != core::compiled::AssetKind::Audio) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_audio_kind_mismatch",
                           std::string(context) + " references non-audio asset '" + id.text() +
                               "'");
            return;
        }
        output.add(audio_descriptor(*asset, channel, source_generation));
    }

    void append_soundtrack(DescriptorAccumulator& output, const core::compiled::VideoVisual& video,
                           core::Diagnostics& collection_diagnostics) const
    {
        const auto* asset = find_asset(video.video);
        const auto found = prepared_videos.find(asset ? asset->id : video.video);
        // The picture reports a video that is not prepared.
        if (found == prepared_videos.end() || found->second->no_source_audio)
            return;
        if (!found->second->cinematic_audio) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_video_soundtrack",
                           "Video '" + video.video.text() +
                               "' plays its soundtrack on a Stage, but the soundtrack was not "
                               "prepared");
            return;
        }
        AudioAssetRequest request{.path =
                                      logical_project_path(found->second->cinematic_audio->path),
                                  .mode = AudioLoadMode::Stream,
                                  .kind = AudioClipKind::Ambience};
        const auto key = make_audio_cache_key(request, source_generation);
        output.add({.request = std::move(request), .cache_key = key});
    }

    void append_visual(DescriptorAccumulator& output, const core::compiled::Visual& visual,
                       core::Diagnostics& collection_diagnostics, std::string_view context,
                       bool retain_alpha_coverage = false) const
    {
        if (const auto* image = std::get_if<core::compiled::ImageVisual>(&visual)) {
            append_asset(output, image->image, core::compiled::AssetKind::Image,
                         collection_diagnostics, context, retain_alpha_coverage);
            return;
        }
        if (const auto* video = std::get_if<core::compiled::VideoVisual>(&visual)) {
            const auto* asset = find_asset(video->video);
            const core::AssetId physical_id = asset ? asset->id : video->video;
            const auto found = prepared_videos.find(physical_id);
            const auto placeholder = found == prepared_videos.end() && allow_deferred_videos
                                         ? placeholder_videos.find(physical_id)
                                         : placeholder_videos.end();
            if (found == prepared_videos.end() && placeholder == placeholder_videos.end() &&
                allow_deferred_videos) {
                output.add_deferred_video(physical_id);
                return;
            }
            const auto resolved = found != prepared_videos.end()
                                      ? core::resolve_direct_video_motion(*found->second, *video)
                                      : (placeholder != placeholder_videos.end()
                                             ? core::resolve_direct_placeholder_video_motion(
                                                   *placeholder->second, *video)
                                             : std::nullopt);
            if (!resolved || resolved->frames.empty()) {
                add_diagnostic(collection_diagnostics, "assets.prefetch_invalid_video_policy",
                               std::string(context) + " requires a playable prepared video");
                return;
            }
            TextureAssetRequest request =
                resolved->is_placeholder
                    ? TextureAssetRequest{.path = "",
                                          .sampler = MaterialTextureSampler::ClampLinear}
                    : prepared_video_texture_request(*resolved, 0);
            const auto cache_key = make_texture_cache_key(request, source_generation);
            output.add({.request = std::move(request), .cache_key = cache_key});
            return;
        }
        const auto& selected = std::get<core::compiled::AnimationVisual>(visual);
        const auto found = animations.find(selected.animation);
        if (found == animations.end()) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_animation",
                           std::string(context) + " references missing Animation '" +
                               selected.animation.text() + "'");
            return;
        }
        const auto& animation = *found->second;
        const auto motion_id = selected.motion.value_or(animation.default_motion);
        const auto motion = std::ranges::find_if(
            animation.motions, [&](const auto& candidate) { return candidate.id == motion_id; });
        if (motion == animation.motions.end()) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_animation_motion",
                           std::string(context) + " references missing Animation motion '" +
                               motion_id.text() + "' on Animation '" + selected.animation.text() +
                               "'");
            return;
        }
        if (motion->kind == core::compiled::AnimationMotionKind::Video) {
            if (!motion->video) {
                add_diagnostic(
                    collection_diagnostics, "assets.prefetch_missing_prepared_video_motion",
                    std::string(context) + " references a video Animation without a Video Asset");
                return;
            }
            const auto* resolved_asset = find_asset(*motion->video);
            const core::AssetId& physical_id = resolved_asset ? resolved_asset->id : *motion->video;
            const auto prepared = prepared_videos.find(physical_id);
            const auto placeholder = prepared == prepared_videos.end() && allow_deferred_videos
                                         ? placeholder_videos.find(physical_id)
                                         : placeholder_videos.end();
            if (prepared == prepared_videos.end() && placeholder == placeholder_videos.end()) {
                if (allow_deferred_videos) {
                    output.add_deferred_video(physical_id);
                    return;
                }
                add_diagnostic(
                    collection_diagnostics, "assets.prefetch_missing_prepared_video_motion",
                    std::string(context) + " references a video Animation without prepared media");
                return;
            }
            const auto resolved =
                prepared != prepared_videos.end()
                    ? core::resolve_prepared_video_motion(*prepared->second, motion->source_range,
                                                          motion->frame_sampling)
                    : core::resolve_placeholder_video_motion(
                          *placeholder->second, motion->source_range, motion->frame_sampling);
            const auto duration =
                resolved ? core::prepared_video_duration_ms(*resolved) : std::nullopt;
            const auto initial =
                duration ? core::compiled::motion_initial_time(
                               core::compiled::localized_video_motion(package->project(), *motion,
                                                                      active_locale),
                               selected.playback.value_or(core::MotionPlaybackPolicy{}), duration)
                         : std::nullopt;
            if (!resolved || !initial || resolved->frames.empty()) {
                add_diagnostic(collection_diagnostics, "assets.prefetch_invalid_video_policy",
                               std::string(context) +
                                   " references an invalid prepared video policy");
                return;
            }
            // Publication needs one drawable seed; subsequent decoding follows requested time.
            TextureAssetRequest request =
                resolved->is_placeholder
                    ? TextureAssetRequest{.path = "",
                                          .sampler = MaterialTextureSampler::ClampLinear}
                    : prepared_video_texture_request(
                          *resolved, core::prepared_video_frame_at(*resolved, *initial));
            const auto cache_key = make_texture_cache_key(request, source_generation);
            output.add({.request = std::move(request), .cache_key = cache_key});
            return;
        }
        for (const auto& frame : motion->frames)
            append_asset(output, frame.image, core::compiled::AssetKind::Image,
                         collection_diagnostics, context, retain_alpha_coverage);
    }

    void append_material(DescriptorAccumulator& output, const core::MaterialId& id,
                         core::Diagnostics& collection_diagnostics, std::string_view context) const
    {
        const auto found = material_dependencies.find(id.text());
        if (found == material_dependencies.end()) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_material",
                           std::string(context) + " references missing material '" + id.text() +
                               "'");
            return;
        }
        core::append_diagnostics(collection_diagnostics, found->second.diagnostics);
        output.add(found->second.descriptors);
    }

    // The base image lease supplies dimensions and filtering. A slot whose color
    // space needs a different upload adds that realization beside it.
    template<class Textures>
    void append_material_textures(DescriptorAccumulator& output, const core::MaterialId& material,
                                  const Textures& textures, core::Diagnostics& diagnostics,
                                  std::string_view context) const
    {
        for (const auto& texture : textures) {
            append_asset(output, texture.source, core::compiled::AssetKind::Image, diagnostics,
                         context);
            append_material_texture_realization(output, material, texture.name, texture.source);
        }
    }

    void append_material_texture_realization(DescriptorAccumulator& output,
                                             const core::MaterialId& material,
                                             std::string_view slot,
                                             const core::AssetId& source) const
    {
        const auto* definition = package->resources().find_material(material);
        const auto* image = find_asset(source);
        if (!definition || !image || !image->sampling)
            return;
        const auto typed = material_texture_override_request(
            *definition, slot, logical_project_path(image->path), image_sampler(*image->sampling));
        output.add(
            {.request = typed, .cache_key = make_texture_cache_key(typed, source_generation)});
    }

    template<class Passes>
    void append_output_postprocess_textures(DescriptorAccumulator& output,
                                            const Passes& passes) const
    {
        for (const auto& pass : passes)
            for (const auto& texture : pass.textures)
                append_material_texture_realization(output, pass.material, texture.name,
                                                    texture.source);
    }

    void append_text_style_material(DescriptorAccumulator& output,
                                    const core::compiled::ResolvedTypography* style,
                                    core::Diagnostics& diagnostics) const
    {
        if (!style || !style->material)
            return;
        append_material(output, style->material->material, diagnostics, "Text Style");
        append_material_textures(output, style->material->material, style->material->textures,
                                 diagnostics, "Text Style sampler override");
    }

    void append_layout(DescriptorAccumulator& output, const core::LayoutId& id,
                       core::Diagnostics& collection_diagnostics, std::string_view context) const
    {
        // Built-in contextual Layouts are system-owned documents realized from system:/ assets.
        // They intentionally do not appear in the compiled project's Layout resource collection,
        // so they have no project dependency closure for structured prefetch to collect.
        if (is_builtin_runtime_layout(id))
            return;
        const auto found = layout_dependencies.find(id);
        if (found == layout_dependencies.end()) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_layout",
                           std::string(context) + " references missing Layout '" + id.text() + "'");
            return;
        }
        core::append_diagnostics(collection_diagnostics, found->second.diagnostics);
        output.add(found->second.descriptors);
    }

    void append_background(DescriptorAccumulator& output,
                           const core::compiled::BackgroundPresentation& background,
                           core::Diagnostics& collection_diagnostics,
                           std::string_view context) const
    {
        if (background.asset)
            append_asset(output, *background.asset, core::compiled::AssetKind::Image,
                         collection_diagnostics, context);
        if (background.material)
            append_material(output, *background.material, collection_diagnostics, context);
    }

    void append_highlight_material(DescriptorAccumulator& output,
                                   const core::compiled::HotspotHighlight& highlight,
                                   core::Diagnostics& collection_diagnostics,
                                   std::string_view context) const
    {
        if (const auto* material =
                std::get_if<core::compiled::MaterialHotspotHighlight>(&highlight)) {
            append_material(output, material->material, collection_diagnostics, context);
            append_material_textures(output, material->material, material->material_textures,
                                     collection_diagnostics, context);
        }
    }

    void append_room_hotspots(DescriptorAccumulator& output,
                              const core::compiled::RoomDefinition& room,
                              core::Diagnostics& collection_diagnostics) const
    {
        if (room.hotspots.empty() || !room.background.asset)
            return;
        bool requires_mask = false;
        HotspotMaskAssetRequest request{
            .owner = core::compiled::RoomHotspotOwnerRef{.room = room.identity.id}, .regions = {}};
        for (const auto& hotspot : room.hotspots) {
            requires_mask |=
                !std::holds_alternative<core::compiled::NoHotspotHighlight>(hotspot.highlight);
            request.regions.push_back({.hotspot = hotspot.id, .bounds = hotspot.shape.bounds});
            append_highlight_material(output, hotspot.highlight, collection_diagnostics,
                                      "Room hotspot highlight");
        }
        if (!requires_mask)
            return;
        const auto* image = find_asset(*room.background.asset);
        if (!image || !image->width || !image->height || *image->width > UINT16_MAX ||
            *image->height > UINT16_MAX) {
            add_diagnostic(collection_diagnostics, "assets.hotspot_mask.invalid_dimensions",
                           "Room hotspot mask source image has invalid dimensions");
            return;
        }
        request.width = static_cast<std::uint16_t>(*image->width);
        request.height = static_cast<std::uint16_t>(*image->height);
        output.add(hotspot_mask_descriptor(std::move(request), source_generation));
    }

    void append_interactable_hotspots(DescriptorAccumulator& output,
                                      const core::InteractableInstanceId& /*instance*/,
                                      const core::compiled::InteractableDefinition& interactable,
                                      core::Diagnostics& collection_diagnostics) const
    {
        if (!interactable.presentation.input_regions.empty() || interactable.presentation.mesh) {
            if (const auto* graph = package->project().feature_contract()) {
                const std::array<core::FeatureDependency, 1> roots{interactable.identity.id};
                append_spatial_resources(output, graph->runtime_demand(roots),
                                         collection_diagnostics);
            }
            for (const auto& region : interactable.presentation.input_regions)
                if (region.alpha_mask && region.mask_mode == core::InputMaskMode::Alpha)
                    append_asset(output, *region.alpha_mask, core::compiled::AssetKind::Image,
                                 collection_diagnostics, "Interactable Input Region alpha mask",
                                 true);
            if (interactable.presentation.mesh && interactable.presentation.mesh->texture &&
                std::ranges::any_of(interactable.presentation.input_regions,
                                    &core::compiled::InteractableInputRegion::sample_visual_alpha))
                append_asset(output, *interactable.presentation.mesh->texture,
                             core::compiled::AssetKind::Image, collection_diagnostics,
                             "Interactable World visual-alpha texture", true);
        }
    }

    void append_character(DescriptorAccumulator& output, const core::CharacterId& character_id,
                          std::optional<core::CharacterPresentationProfileId> requested_profile,
                          std::optional<core::CharacterPoseId> requested_pose,
                          std::optional<core::CharacterExpressionId> requested_expression,
                          std::optional<core::CharacterAppearanceId> requested_appearance,
                          core::Diagnostics& collection_diagnostics, std::string_view context) const
    {
        const auto found = characters.find(character_id);
        if (found == characters.end()) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_character",
                           std::string(context) + " references missing character '" +
                               character_id.text() + "'");
            return;
        }
        const auto& character = *found->second;
        const core::CharacterPresentationProfileId profile_id =
            requested_profile.value_or(character.defaults.profile_id);
        const auto profile =
            std::find_if(character.profiles.begin(), character.profiles.end(),
                         [&](const auto& candidate) { return candidate.id == profile_id; });
        if (profile == character.profiles.end()) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_profile",
                           std::string(context) + " references missing profile '" +
                               profile_id.text() + "' on character '" + character_id.text() + "'");
            return;
        }
        const core::CharacterExpressionId expression_id =
            requested_expression.value_or(character.defaults.expression_id);
        const auto expression =
            std::find_if(character.expressions.begin(), character.expressions.end(),
                         [&](const core::compiled::CharacterExpression& candidate) {
                             return candidate.id == expression_id;
                         });
        if (expression == character.expressions.end()) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_expression",
                           std::string(context) + " references missing expression '" +
                               expression_id.text() + "' on character '" + character_id.text() +
                               "'");
            return;
        }
        const core::CharacterPoseId pose_id = requested_pose.value_or(profile->default_pose_id);
        const auto pose = std::find_if(profile->poses.begin(), profile->poses.end(),
                                       [&](const core::compiled::CharacterPose& candidate) {
                                           return candidate.id == pose_id;
                                       });
        if (pose == profile->poses.end()) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_pose",
                           std::string(context) + " references missing pose '" + pose_id.text() +
                               "' on character '" + character_id.text() + "'");
            return;
        }
        const auto profile_overrides =
            [&](const auto& semantic) -> const core::compiled::CharacterProfileLayerOverrides* {
            const auto item = std::find_if(
                semantic.profiles.begin(), semantic.profiles.end(),
                [&](const auto& candidate) { return candidate.profile_id == profile_id; });
            return item == semantic.profiles.end() ? nullptr : &*item;
        };
        const auto default_expression = std::find_if(
            character.expressions.begin(), character.expressions.end(), [&](const auto& candidate) {
                return candidate.id == character.defaults.expression_id;
            });
        const auto* expression_overrides = profile_overrides(*expression);
        if (expression_overrides == nullptr && expression != default_expression &&
            default_expression != character.expressions.end())
            expression_overrides = profile_overrides(*default_expression);
        const core::compiled::CharacterProfileLayerOverrides* appearance_overrides = nullptr;
        const auto appearance_id =
            requested_appearance ? requested_appearance : character.defaults.appearance_id;
        if (appearance_id) {
            const auto appearance =
                std::find_if(character.appearances.begin(), character.appearances.end(),
                             [&](const auto& candidate) { return candidate.id == *appearance_id; });
            if (appearance != character.appearances.end())
                appearance_overrides = profile_overrides(*appearance);
        }
        if (profile->model) {
            append_asset(output, profile->model->asset, core::compiled::AssetKind::Model,
                         collection_diagnostics, context);
            auto materials = profile->model->material_overrides;
            for (const auto* mapping : {expression_overrides, appearance_overrides})
                if (mapping && mapping->model)
                    for (const auto& [slot, application] : mapping->model->material_overrides)
                        materials.insert_or_assign(slot, application);
            for (const auto& [slot, application] : materials) {
                (void)slot;
                append_material(output, application.material, collection_diagnostics, context);
                append_material_textures(output, application.material, application.textures,
                                         collection_diagnostics, context);
            }
        }
        for (const auto& layer_definition : profile->layers) {
            const auto layer =
                std::find_if(pose->layers.begin(), pose->layers.end(), [&](const auto& candidate) {
                    return candidate.layer_id == layer_definition.id;
                });
            if (layer == pose->layers.end())
                continue;
            auto visual = layer->visual;
            auto material = layer->material;
            bool visible = layer->visible;
            const auto apply =
                [&](const core::compiled::CharacterProfileLayerOverrides* overrides) {
                    if (overrides == nullptr)
                        return;
                    const auto patch =
                        std::find_if(overrides->layers.begin(), overrides->layers.end(),
                                     [&](const auto& candidate) {
                                         return candidate.layer_id == layer_definition.id;
                                     });
                    if (patch == overrides->layers.end())
                        return;
                    if (patch->visual.specified)
                        visual = patch->visual.value;
                    if (patch->material.specified)
                        material = patch->material.value;
                    if (patch->visible)
                        visible = *patch->visible;
                };
            apply(expression_overrides);
            apply(appearance_overrides);
            if (!visible)
                continue;
            if (visual)
                append_visual(output, *visual, collection_diagnostics, context);
            if (material)
                append_material(output, *material, collection_diagnostics, context);
        }
        for (const auto& clip : profile->animation_clips) {
            for (const auto& frame : clip.frames) {
                for (const auto& layer : frame.layers) {
                    if (layer.visual.specified && layer.visual.value)
                        append_visual(output, *layer.visual.value, collection_diagnostics, context);
                    if (layer.material.specified && layer.material.value)
                        append_material(output, *layer.material.value, collection_diagnostics,
                                        context);
                }
            }
        }
        for (const auto& gesture : character.gestures) {
            const auto gesture_profile = std::find_if(
                gesture.profiles.begin(), gesture.profiles.end(),
                [&](const auto& candidate) { return candidate.profile_id == profile_id; });
            if (gesture_profile == gesture.profiles.end())
                continue;
            for (const auto& cue : gesture_profile->cues) {
                if (const auto* audio = std::get_if<core::compiled::CharacterAudioGestureCue>(&cue))
                    append_asset(output, audio->asset, core::compiled::AssetKind::Audio,
                                 collection_diagnostics, context);
            }
        }
    }

    void append_spatial_resources(DescriptorAccumulator& output,
                                  core::Result<core::FeatureClosure, core::Diagnostics> closure,
                                  core::Diagnostics& diagnostics) const
    {
        if (!closure) {
            const auto& errors = closure.error();
            diagnostics.insert(diagnostics.end(), errors.begin(), errors.end());
            return;
        }
        for (const auto& resource : closure.value_if()->resources) {
            std::visit(
                [&](const auto& id) {
                    using T = std::decay_t<decltype(id)>;
                    if constexpr (std::is_same_v<T, core::AssetId>) {
                        if (const auto* asset = find_asset(id)) {
                            if (asset->kind == core::compiled::AssetKind::Audio)
                                append_audio(output, id, core::compiled::AudioPurpose::SoundEffect,
                                             diagnostics, "Stage dependency");
                            else
                                append_asset(output, id, asset->kind, diagnostics,
                                             "Stage dependency");
                        }
                    } else if constexpr (std::is_same_v<T, core::AnimationId>) {
                        if (const auto* animation = package->project().find_animation(id))
                            for (const auto& motion : animation->motions)
                                append_visual(output,
                                              core::compiled::AnimationVisual{id, motion.id},
                                              diagnostics, "Stage dependency");
                    } else if constexpr (std::is_same_v<T, core::LayoutId>) {
                        append_layout(output, id, diagnostics, "Stage dependency");
                    } else if constexpr (std::is_same_v<T, core::MaterialId>) {
                        append_material(output, id, diagnostics, "Stage dependency");
                    }
                },
                resource);
        }
        for (const auto& id : closure.value_if()->explicit_region_masks)
            append_asset(output, id, core::compiled::AssetKind::Image, diagnostics,
                         "Stage explicit region mask", false, true);
        for (const auto& mask : closure.value_if()->region_highlight_masks) {
            const auto* asset = find_asset(mask.asset);
            if (!asset || asset->kind != core::compiled::AssetKind::Image) {
                add_diagnostic(diagnostics, "assets.region_highlight_asset_missing",
                               "Region highlight requires an Image Asset: " + mask.asset.text());
                continue;
            }
            if (mask.selection.mode == core::InputMaskMode::Alpha)
                append_asset(output, mask.asset, core::compiled::AssetKind::Image, diagnostics,
                             "Stage alpha region mask", true);
            auto descriptor = texture_descriptor(*asset, source_generation, false);
            auto& request = std::get<TextureAssetRequest>(descriptor.request);
            request.sampler = MaterialTextureSampler::ClampNearest;
            request.region_highlight = mask.selection;
            descriptor.cache_key = make_texture_cache_key(request, source_generation);
            output.add(std::move(descriptor));
        }
    }

    // The mounted graph carries typed Stage Text Style roots, but an inline
    // or localized message may also select per-span Materials. Resolve the
    // actual occurrence before publication, including hidden/reveal-zero
    // nodes (the renderer admits their complete glyph layout).
    void append_stage_text_materials(DescriptorAccumulator& output,
                                     const core::StageSnapshot& snapshot,
                                     core::Diagnostics& diagnostics) const
    {
        const auto& project = package->project();
        const auto locale =
            active_locale.empty() ? project.localization().default_locale : active_locale;
        std::optional<decltype(project_font_config(project, locale))> config;
        std::set<core::MaterialId> ids;
        for (const auto& stage : snapshot.stages)
            for (const auto& node : stage.nodes)
                for (const auto& attachment : node.attachments) {
                    const auto* text = std::get_if<core::StageText>(&attachment);
                    if (!text)
                        continue;
                    if (!config)
                        config.emplace(project_font_config(project, locale));
                    const auto default_style = config->locale_styles.find(locale);
                    const auto* base = text->style ? config->named_style(text->style->text())
                                       : default_style != config->locale_styles.end()
                                           ? &default_style->second
                                           : nullptr;
                    append_text_style_material(output, base, diagnostics);
                    if (text->content.markup == core::TextMarkup::Plain)
                        continue;
                    std::string value;
                    if (const auto* literal = std::get_if<core::InlineText>(&text->content.source))
                        value = literal->value;
                    else if (const auto* message =
                                 std::get_if<core::MessageRef>(&text->content.source)) {
                        const auto realized =
                            core::MessageRealizer(project.localization())
                                .realize({message->id, locale, {}, text->content.markup});
                        if (!realized) {
                            add_diagnostic(diagnostics, "assets.stage_text_message_unavailable",
                                           "Cannot realize mounted Stage Text Message");
                            continue;
                        }
                        value = realized->text;
                    } else {
                        add_diagnostic(diagnostics, "assets.stage_text_source_invalid",
                                       "Stage Text cannot execute Lua");
                        continue;
                    }
                    auto document = core::parse_rich_text(value, {.static_text = true});
                    if (!document.diagnostics.empty()) {
                        diagnostics.insert(diagnostics.end(), document.diagnostics.begin(),
                                           document.diagnostics.end());
                        continue;
                    }
                    if (const auto& materials = package->shader_materials()) {
                        for (const auto& diagnostic :
                             resolve_active_text_material_occurrences(*materials, document))
                            if (diagnostic.severity == MaterialDiagnosticSeverity::Error)
                                add_diagnostic(diagnostics, "assets.stage_text_material_invalid",
                                               diagnostic.message);
                    }
                    for (const auto& run : document.runs) {
                        if (run.icon)
                            append_asset(output, run.icon->asset_id,
                                         core::compiled::AssetKind::Image, diagnostics,
                                         "mounted Stage Text icon");
                        if (!run.style.material_id.empty()) {
                            const auto id = core::MaterialId::create(run.style.material_id);
                            if (id)
                                ids.insert(*id.value_if());
                        } else if (!run.style.style_id.empty()) {
                            append_text_style_material(
                                output, config->named_style(run.style.style_id), diagnostics);
                        }
                    }
                }
        for (const auto& id : ids)
            append_material(output, id, diagnostics, "mounted Stage Text span");
    }

    void append_room(DescriptorAccumulator& output, const core::RoomId& id,
                     core::Diagnostics& collection_diagnostics) const
    {
        const auto found = rooms.find(id);
        if (found == rooms.end()) {
            add_diagnostic(collection_diagnostics, "assets.prefetch_missing_room",
                           "prefetch target references missing Room '" + id.text() + "'");
            return;
        }
        const auto& room = *found->second;
        const auto& project = package->project();
        if (const auto* graph = project.feature_contract(); graph && project.spatial()) {
            const auto& mounts = project.spatial()->room_mounts;
            if (const auto slots = mounts.find(id); slots != mounts.end()) {
                std::vector<core::StageId> predicted;
                for (const auto& mount : slots->second) {
                    predicted.push_back(mount.stage);
                    const auto stage = project.spatial()->stages.find(mount.stage);
                    if (stage != project.spatial()->stages.end()) {
                        for (const auto& camera_output : stage->second.outputs)
                            append_output_postprocess_textures(output, camera_output.postprocess);
                        for (const auto& cast : stage->second.cast)
                            append_character(output, cast.character, cast.profile_id, cast.pose_id,
                                             cast.expression_id, cast.appearance_id,
                                             collection_diagnostics, "Stage cast");
                    }
                }
                append_spatial_resources(output, graph->speculative_prefetch(predicted),
                                         collection_diagnostics);
            }
        }
        append_background(output, room.background, collection_diagnostics, "Room background");
        append_room_hotspots(output, room, collection_diagnostics);
        for (const auto& placement : room.placements) {
            if (placement.presentation.layout)
                append_layout(output, *placement.presentation.layout, collection_diagnostics,
                              "Room placement");
        }
        for (const auto& overlay : room.overlays)
            append_layout(output, overlay.layout, collection_diagnostics, "Room overlay");
        for (const auto& cast : room.cast) {
            append_character(output, cast.character, cast.profile_id, cast.pose_id,
                             cast.expression_id, cast.appearance_id, collection_diagnostics,
                             "Room cast");
        }
        for (const auto& prop : room.props) {
            if (prop.asset)
                append_asset(output, *prop.asset, core::compiled::AssetKind::Image,
                             collection_diagnostics, "Room prop");
            if (prop.material)
                append_material(output, *prop.material, collection_diagnostics, "Room prop");
        }
        for (const auto& environment : room.environments) {
            if (environment.visual)
                append_visual(output, *environment.visual, collection_diagnostics,
                              "Room environment");
            append_material(output, environment.material, collection_diagnostics,
                            "Room environment");
        }
        if (const auto initial = initial_characters_by_room.find(id);
            initial != initial_characters_by_room.end()) {
            for (const auto* character : initial->second)
                append_character(output, character->identity.id, std::nullopt, std::nullopt,
                                 std::nullopt, std::nullopt, collection_diagnostics,
                                 "Room initial character");
        }
        if (const auto initial = initial_interactables_by_room.find(id);
            initial != initial_interactables_by_room.end()) {
            for (const auto& placed : initial->second) {
                const auto* interactable = placed.definition;
                if (interactable->presentation.visual) {
                    const bool retain_alpha_coverage = std::ranges::any_of(
                        interactable->presentation.input_regions,
                        [](const auto& region) { return region.sample_visual_alpha; });
                    append_visual(output, *interactable->presentation.visual,
                                  collection_diagnostics, "Room initial interactable",
                                  retain_alpha_coverage);
                }
                const auto effective_material = placed.declaration->material_override
                                                    ? placed.declaration->material_override
                                                    : interactable->presentation.material;
                if (effective_material)
                    append_material(output, *effective_material, collection_diagnostics,
                                    "Room initial interactable");
                for (const auto& texture : interactable->presentation.material_textures) {
                    append_asset(output, texture.source, core::compiled::AssetKind::Image,
                                 collection_diagnostics,
                                 "Room initial interactable Definition Material texture");
                    if (effective_material)
                        append_material_texture_realization(output, *effective_material,
                                                            texture.name, texture.source);
                }
                for (const auto& texture : placed.declaration->material_textures) {
                    append_asset(output, texture.source, core::compiled::AssetKind::Image,
                                 collection_diagnostics,
                                 "Room initial interactable Instance Material texture");
                    if (effective_material)
                        append_material_texture_realization(output, *effective_material,
                                                            texture.name, texture.source);
                }
                append_interactable_hotspots(output, placed.instance, *interactable,
                                             collection_diagnostics);
            }
        }
    }
};

StructuredAssetDependencyIndex::StructuredAssetDependencyIndex(
    std::shared_ptr<const Impl> impl) noexcept
    : m_impl(std::move(impl))
{
}

StructuredAssetDependencyIndex StructuredAssetDependencyIndex::build(
    const core::LoadedCompiledPackage& package, std::string_view active_renderer_variant,
    AssetSourceGeneration source_generation, std::string_view active_locale,
    std::optional<std::string_view> voice_locale)
{
    auto impl = std::make_shared<Impl>();
    impl->package = &package;
    impl->allow_deferred_videos = package.allow_deferred_videos();
    impl->source_generation = source_generation;
    impl->renderer_variant = active_renderer_variant;
    if (active_locale.empty())
        active_locale = package.project().localization().default_locale;
    impl->active_locale = active_locale;
    if (voice_locale)
        impl->voice_locale = std::string(*voice_locale);

    if (!source_generation.valid()) {
        add_diagnostic(impl->diagnostics, "assets.prefetch_invalid_source_generation",
                       "structured dependency indexes require a valid source generation",
                       core::ErrorSeverity::Error);
        impl->configuration_diagnostics.push_back(impl->diagnostics.back());
    }
    if (active_renderer_variant.empty()) {
        add_diagnostic(impl->diagnostics, "assets.prefetch_missing_renderer_variant",
                       "structured dependency indexes require the active renderer shader variant",
                       core::ErrorSeverity::Error);
        impl->configuration_diagnostics.push_back(impl->diagnostics.back());
    }

    const auto& project = package.project();
    for (const auto& entry : package.manifest().entries)
        impl->package_entry_sizes.emplace(entry.path, entry.size);
    for (const auto& asset : project.assets()) {
        const auto* resolved = project.resolve_asset(asset.id, active_locale);
        const auto* registered =
            resolved != nullptr ? package.resources().find_asset(resolved->id) : nullptr;
        if (registered != nullptr) {
            impl->assets.emplace(asset.id, registered);
            impl->assets_by_logical_path.emplace(logical_project_path(registered->path),
                                                 registered);
        } else {
            add_diagnostic(impl->diagnostics, "assets.prefetch_asset_registry_miss",
                           "prepared resource registry is missing asset '" + asset.id.text() + "'",
                           core::ErrorSeverity::Error);
        }
    }
    for (const auto& animation : project.animations())
        impl->animations.emplace(animation.id, &animation);
    for (const auto& prepared : package.prepared_media().videos)
        impl->prepared_videos.emplace(prepared.asset, &prepared);
    if (impl->allow_deferred_videos) {
        for (const auto& placeholder : package.placeholder_videos())
            impl->placeholder_videos.emplace(placeholder.asset, &placeholder);
    }
    for (const auto& layout : project.layouts()) {
        const auto* registered = package.resources().find_layout(layout.id);
        if (registered != nullptr) {
            impl->layouts.emplace(layout.id, registered);
        } else {
            add_diagnostic(impl->diagnostics, "assets.prefetch_layout_registry_miss",
                           "prepared resource registry is missing Layout '" + layout.id.text() +
                               "'",
                           core::ErrorSeverity::Error);
        }
    }
    for (const auto& character : project.characters()) {
        impl->characters.emplace(character.identity.id, &character);
        if (const auto* location = std::get_if<core::compiled::RoomLocation>(
                &character.initial_world_state.location)) {
            impl->initial_characters_by_room[location->room].push_back(&character);
        }
    }
    for (const auto& room : project.rooms())
        impl->rooms.emplace(room.identity.id, &room);
    for (const auto& instance : project.interactable_instances()) {
        const auto* definition = project.find_interactable_definition(instance.definition);
        if (definition == nullptr)
            continue;
        impl->interactables.emplace(instance.id, definition);
        if (const auto* location = std::get_if<core::compiled::RoomLocation>(&instance.location))
            impl->initial_interactables_by_room[location->room].push_back(
                Impl::InitialInteractable{instance.id, definition, &instance});
    }

    if (package.shader_materials()) {
        for (const auto& material : package.shader_materials()->materials) {
            auto material_id = core::MaterialId::create(material.id.string());
            if (!material_id) {
                add_diagnostic(impl->diagnostics, "assets.prefetch_invalid_material_id",
                               "prepared material has invalid domain ID '" + material.id.string() +
                                   "'",
                               core::ErrorSeverity::Error);
                continue;
            }
            const auto* registered = package.resources().find_material(*material_id.value_if());
            if (registered == nullptr) {
                add_diagnostic(impl->diagnostics, "assets.prefetch_material_registry_miss",
                               "prepared resource registry is missing material '" +
                                   material.id.string() + "'",
                               core::ErrorSeverity::Error);
                continue;
            }
            DescriptorAccumulator dependencies;
            core::Diagnostics material_diagnostics;
            MaterialAssetRequest material_request{.id = registered->id.string()};
            dependencies.add(
                {.request = material_request,
                 .cache_key = make_material_cache_key(material_request, source_generation)});

            const auto resolution = resolve_material_shader_program(
                *package.shader_materials(), registered->id, active_renderer_variant);
            if (resolution.program) {
                ShaderProgramAssetRequest shader_request{.resolution = *resolution.program};
                dependencies.add({.request = shader_request,
                                  .cache_key = make_shader_program_cache_key(shader_request,
                                                                             source_generation)});
            } else {
                add_diagnostic(material_diagnostics, "assets.prefetch_shader_resolution_failed",
                               "material '" + registered->id.string() +
                                   "' could not resolve a shader program for renderer variant '" +
                                   std::string(active_renderer_variant) + "'");
            }

            for (const auto& assignment : registered->textures) {
                if (!static_package_texture(assignment.source))
                    continue;
                const auto texture =
                    material_texture_request(material.role, assignment.sampler, assignment.source,
                                             assignment.filtering, assignment.color_space);
                dependencies.add({.request = texture,
                                  .cache_key = make_texture_cache_key(texture, source_generation)});
            }
            impl->material_dependencies.emplace(
                registered->id.string(),
                Impl::MaterialDependencies{.descriptors = dependencies.take(),
                                           .diagnostics = std::move(material_diagnostics)});
        }
    }

    for (const auto& layout : project.layouts()) {
        DescriptorAccumulator dependencies;
        core::Diagnostics layout_diagnostics;
        if (package.resources().find_layout(layout.id) == nullptr) {
            add_diagnostic(layout_diagnostics, "assets.prefetch_layout_registry_miss",
                           "prepared resource registry is missing Layout '" + layout.id.text() +
                               "'",
                           core::ErrorSeverity::Error);
        }
        for (const auto& font : layout.dependencies.fonts)
            impl->append_asset(dependencies, font, core::compiled::AssetKind::Font,
                               layout_diagnostics, "Layout font dependency");
        for (const auto& image : layout.dependencies.images)
            impl->append_asset(dependencies, image, core::compiled::AssetKind::Image,
                               layout_diagnostics, "Layout image dependency");
        for (const auto& application : layout.dependencies.materials) {
            impl->append_material(dependencies, application.material, layout_diagnostics,
                                  "Layout material dependency");
            for (const auto& texture : application.textures)
                impl->append_asset(dependencies, texture.source, core::compiled::AssetKind::Image,
                                   layout_diagnostics, "Layout Material texture dependency");
        }
        impl->layout_dependencies.emplace(
            layout.id, Impl::LayoutDependencies{.descriptors = dependencies.take(),
                                                .diagnostics = std::move(layout_diagnostics)});
    }

    return StructuredAssetDependencyIndex(std::move(impl));
}

AssetSourceGeneration StructuredAssetDependencyIndex::source_generation() const noexcept
{
    return m_impl->source_generation;
}

const core::Diagnostics& StructuredAssetDependencyIndex::diagnostics() const noexcept
{
    return m_impl->diagnostics;
}

MandatoryAssetDependencyCollector::MandatoryAssetDependencyCollector(
    StructuredAssetDependencyIndex index) noexcept
    : m_index(std::move(index))
{
}

void collect_model_demands(std::vector<StructuredAssetRequestDescriptor>& requests,
                           const core::StageSnapshot& snapshot, const ModelImageLookup& lookup,
                           core::Diagnostics& diagnostics)
{
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            for (const auto& attachment : node.attachments) {
                const auto* model = std::get_if<core::Model>(&attachment);
                if (!model)
                    continue;
                const auto path = "project:/" + core::prepared_model_path(model->asset.text());
                const auto found = std::ranges::find_if(requests, [&](const auto& entry) {
                    const auto* request = std::get_if<ModelAssetRequest>(&entry.request);
                    return request && request->path == path;
                });
                if (found == requests.end())
                    continue;
                ModelTextureDemand demand{model->occurrence, {}};
                for (const auto& [slot, id] : model->textures) {
                    auto image = lookup(id);
                    if (!image) {
                        diagnostics.push_back(
                            {"model.texture_missing", "Missing Model Image: " + id.text()});
                        continue;
                    }
                    demand.images.emplace(slot, std::move(*image));
                }
                found->model_demands.push_back(std::move(demand));
            }
}

void collect_controller_model_demands(std::vector<StructuredAssetRequestDescriptor>& requests,
                                      const core::StageSnapshot& snapshot,
                                      const core::FeatureContractGraph& graph,
                                      const ModelAssetLookup& assets,
                                      const ModelImageLookup& images,
                                      core::Diagnostics& diagnostics)
{
    // Group by Model Asset and union only the images reachable by Controllers
    // which can instantiate that Asset. This prefetches leases, not authority.
    std::map<core::AssetId, std::set<core::AssetId>> scopes;
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes) {
            if (!std::ranges::any_of(node.attachments, [](const auto& item) {
                    return std::holds_alternative<core::StageControllerAttachment>(item);
                }))
                continue;
            auto scope = graph.controller_allowlist(snapshot, node.occurrence);
            if (!scope) {
                diagnostics.insert(diagnostics.end(), scope.error().begin(), scope.error().end());
                continue;
            }
            std::set<core::AssetId> candidates;
            std::set<core::AssetId> models;
            for (const auto& resource : scope.value().readiness.resources)
                if (const auto* id = std::get_if<core::AssetId>(&resource))
                    if (const auto* asset = assets(*id)) {
                        if (asset->kind == core::compiled::AssetKind::Image)
                            candidates.insert(*id);
                        else if (asset->model_spawn)
                            models.insert(*id);
                    }
            for (const auto& model : models)
                scopes[model].insert(candidates.begin(), candidates.end());
        }
    for (const auto& [id, candidates] : scopes) {
        const auto* asset = assets(id);
        const auto path = "project:/" + core::prepared_model_path(id.text());
        const auto request = std::ranges::find_if(requests, [&](const auto& entry) {
            const auto* geometry = std::get_if<ModelAssetRequest>(&entry.request);
            return geometry && geometry->path == path;
        });
        if (!asset || !asset->model_spawn || request == requests.end())
            continue;
        std::vector<TextureAssetRequest> overrides;
        for (const auto& image : candidates)
            if (auto value = images(image))
                overrides.push_back(std::move(*value));
        for (const auto& scene : asset->model_spawn->scenes) {
            ModelTextureDemand demand{scene.model.occurrence, {}, overrides};
            for (const auto& [slot, image] : scene.model.textures)
                if (auto value = images(image))
                    demand.images.emplace(slot, std::move(*value));
                else
                    diagnostics.push_back(
                        {"model.texture_missing", "Missing Model binding Image: " + image.text()});
            request->model_demands.push_back(std::move(demand));
        }
    }
}

core::DiagnosticResult<std::map<core::ModelTextureKey, TextureAssetRequest>>
model_texture_requests(const ModelAsset& asset, const ModelTextureDemand& demand)
{
    using Output = core::DiagnosticResult<std::map<core::ModelTextureKey, TextureAssetRequest>>;
    auto pose = core::evaluate_static_model_pose(asset.model, asset.mesh_bounds, demand.selection,
                                                 core::identity_matrix);
    if (!pose)
        return Output::failure(pose.error());
    std::map<core::ModelTextureKey, TextureAssetRequest> result;
    std::set<std::uint32_t> visited;
    for (const auto& sample : pose.value().nodes) {
        const auto mesh = asset.model.nodes[sample.node].mesh;
        if (!mesh)
            continue;
        for (const auto& primitive : asset.model.meshes[*mesh].primitives) {
            if (!primitive.material || !visited.insert(*primitive.material).second)
                continue;
            const auto index = *primitive.material;
            const auto& material = asset.model.materials[index];
            static constexpr auto all_channels = [] {
                std::array<core::ModelTextureChannel, core::model_texture_channels.size() +
                                                          core::model_mtoon_texture_channels.size()>
                    channels{};
                std::ranges::copy(core::model_texture_channels, channels.begin());
                std::ranges::copy(core::model_mtoon_texture_channels,
                                  channels.begin() + core::model_texture_channels.size());
                return channels;
            }();
            const auto channels =
                material.mtoon
                    ? std::span<const core::ModelTextureChannel>{all_channels}
                    : std::span<const core::ModelTextureChannel>{core::model_texture_channels};
            for (const auto channel : channels) {
                const core::ModelTextureKey key{index, channel};
                if (material.unlit && channel != core::ModelTextureChannel::BaseColor &&
                    !demand.images.contains(key))
                    continue;
                const auto slot = material.runtime_texture(channel);
                const auto image = demand.images.find(key);
                if (!slot && image == demand.images.end())
                    continue;
                TextureAssetRequest request;
                std::optional<core::compiled::ImageSampling> filter;
                if (image != demand.images.end()) {
                    request.path = image->second.path;
                    filter = image->second.sampler == MaterialTextureSampler::ClampNearest
                                 ? core::compiled::ImageSampling::Nearest
                                 : core::compiled::ImageSampling::Linear;
                } else {
                    const auto& image_info = asset.model.images[slot->image];
                    request.path =
                        asset.path.substr(0, asset.path.rfind('/') + 1) +
                        core::prepared_model_image_filename(slot->image, image_info.mime_type);
                }
                const auto color_space =
                    channel == core::ModelTextureChannel::BaseColor ||
                            channel == core::ModelTextureChannel::Emissive ||
                            channel == core::ModelTextureChannel::MToonShade ||
                            channel == core::ModelTextureChannel::MToonMatcap ||
                            channel == core::ModelTextureChannel::MToonRim
                        ? TextureColorSpace::Srgb
                        : TextureColorSpace::Linear;
                request.model_sampling = model_texture_sampling(
                    slot.value_or(core::PreparedModelTextureSlot{}), filter, color_space);
                result.emplace(key, std::move(request));
            }
        }
    }
    for (const auto& [index, image] : demand.images)
        if (!result.contains(index))
            return Output::failure({"model.texture_slot_invalid",
                                    "Model texture slot is outside the selected geometry."});
    return Output::success(std::move(result));
}

std::vector<TextureAssetRequest> model_override_texture_requests(
    const ModelAsset& asset, const ModelTextureDemand& demand,
    const std::map<core::ModelTextureKey, TextureAssetRequest>& defaults)
{
    std::vector<TextureAssetRequest> result;
    if (demand.override_images.empty())
        return result;
    // Dynamic overrides can also fill a channel with no embedded image. Admit
    // the distinct wrap/color-space variants needed by the selected geometry.
    using Variant = std::tuple<core::ModelWrap, core::ModelWrap, TextureColorSpace>;
    std::set<Variant> variants;
    for (const auto& [key, request] : defaults) {
        (void)key;
        if (request.model_sampling)
            variants.emplace(request.model_sampling->wrap_u, request.model_sampling->wrap_v,
                             request.model_sampling->color_space);
    }
    const auto pose = core::evaluate_static_model_pose(asset.model, asset.mesh_bounds,
                                                       demand.selection, core::identity_matrix);
    if (!pose)
        return result;
    for (const auto& sample : pose.value().nodes) {
        const auto mesh = asset.model.nodes[sample.node].mesh;
        if (!mesh)
            continue;
        for (const auto& primitive : asset.model.meshes[*mesh].primitives) {
            if (!primitive.material)
                continue;
            const auto& material = asset.model.materials[*primitive.material];
            for (const auto channel : core::model_texture_channels) {
                const auto slot =
                    material.texture(channel).value_or(core::PreparedModelTextureSlot{});
                const auto color = channel == core::ModelTextureChannel::BaseColor ||
                                           channel == core::ModelTextureChannel::Emissive
                                       ? TextureColorSpace::Srgb
                                       : TextureColorSpace::Linear;
                variants.emplace(slot.wrap_u, slot.wrap_v, color);
            }
        }
    }
    for (const auto& image : demand.override_images)
        for (const auto& [u, v, color] : variants) {
            core::PreparedModelTextureSlot slot{};
            slot.wrap_u = u;
            slot.wrap_v = v;
            TextureAssetRequest request{.path = image.path};
            request.model_sampling =
                model_texture_sampling(slot,
                                       image.sampler == MaterialTextureSampler::ClampNearest
                                           ? core::compiled::ImageSampling::Nearest
                                           : core::compiled::ImageSampling::Linear,
                                       color);
            result.push_back(std::move(request));
        }
    return result;
}

static void collect_package_models(MandatoryAssetDependencyClosure& result,
                                   const StructuredAssetDependencyIndex::Impl& impl,
                                   const core::StageSnapshot& snapshot)
{
    const auto image_lookup = [&](const core::AssetId& id) -> std::optional<TextureAssetRequest> {
        const auto* image = impl.find_asset(id);
        if (!image || !image->sampling)
            return std::nullopt;
        return std::get<TextureAssetRequest>(
            texture_descriptor(*image, impl.source_generation, false).request);
    };
    collect_model_demands(result.requests, snapshot, image_lookup, result.diagnostics);
    if (const auto* graph = impl.package->project().feature_contract())
        collect_controller_model_demands(
            result.requests, snapshot, *graph,
            [&](const core::AssetId& id) { return impl.find_asset(id); }, image_lookup,
            result.diagnostics);
}

MandatoryAssetDependencyClosure MandatoryAssetDependencyCollector::collect_spatial_residency(
    const core::StageSnapshot* candidate, const core::StageSnapshot* predecessor) const
{
    MandatoryAssetDependencyClosure result;
    const auto& impl = *m_index.m_impl;
    std::map<CacheIdentity, SeenDescriptorState> seen;
    DescriptorAccumulator output(&seen);
    if (const auto* graph = impl.package->project().feature_contract())
        impl.append_spatial_resources(output, graph->mounted_residency(candidate, predecessor),
                                      result.diagnostics);
    for (const auto* snapshot : {candidate, predecessor})
        if (snapshot) {
            impl.append_stage_text_materials(output, *snapshot, result.diagnostics);
            for (const auto& camera_output : snapshot->outputs) {
                const auto* viewport = std::get_if<core::ViewportOutput>(&camera_output.target);
                if (!viewport || viewport->visible)
                    impl.append_output_postprocess_textures(output, camera_output.postprocess);
            }
        }
    result.requests = output.take();
    result.deferred_videos = output.take_deferred_videos();
    for (const auto* snapshot : {candidate, predecessor})
        if (snapshot)
            collect_package_models(result, impl, *snapshot);
    return result;
}

MandatoryAssetDependencyClosure
MandatoryAssetDependencyCollector::collect(const MandatoryAssetDependencyContext& context) const
{
    MandatoryAssetDependencyClosure result;
    result.diagnostics = m_index.m_impl->configuration_diagnostics;
    std::map<CacheIdentity, SeenDescriptorState> seen;
    core::Diagnostics current_diagnostics;

    DescriptorAccumulator current(&seen);
    for (const auto& asset : context.motion_clip_assets)
        m_index.m_impl->append_asset(current, asset, core::compiled::AssetKind::Model,
                                     current_diagnostics, "Model Clip Motion Track");
    if (context.transition_material) {
        const auto& impl = *m_index.m_impl;
        if (const auto* graph = impl.package->project().feature_contract()) {
            const std::array roots{core::FeatureDependency{*context.transition_material}};
            impl.append_spatial_resources(current, graph->runtime_demand(roots),
                                          current_diagnostics);
        } else {
            impl.append_material(current, *context.transition_material, current_diagnostics,
                                 "Room transition Material");
        }
    }
    // Project-level typography may be used by ActiveText even when there is
    // no authored Stage. Its declared faces and default Materials belong to
    // the mandatory publication, not just export's resource closure.
    const auto& typography_project = m_index.m_impl->package->project();
    if (const auto* graph = typography_project.feature_contract()) {
        auto roots = core::compiled_typography_roots(typography_project.typography());
        for (const auto& locale : typography_project.localization().locales)
            roots.insert(roots.end(), locale.font_stack.begin(), locale.font_stack.end());
        m_index.m_impl->append_spatial_resources(current, graph->runtime_demand(roots),
                                                 current_diagnostics);
        // Acquire the configured family itself as well as its face Assets.
        // A Font Family ID need not equal any of its Asset IDs.
        for (const auto& [id, family] : typography_project.typography().font_families) {
            (void)family;
            FontAssetRequest request{.alias = id.text(),
                                     .source_path = std::nullopt,
                                     .style = TextFontRegular,
                                     .language = "und",
                                     .size = 0.0f};
            current.add(
                {.request = request,
                 .cache_key = make_font_cache_key(request, m_index.m_impl->source_generation)});
        }
    }
    if (const auto* snapshot = context.current_presentation) {
        const auto& text = snapshot->text_and_choice;
        const auto* body = text.active_text_body ? &*text.active_text_body
                                                 : (text.text ? &text.text->text : nullptr);
        if (body && !body->empty()) {
            const auto& impl = *m_index.m_impl;
            const auto locale = impl.active_locale.empty()
                                    ? typography_project.localization().default_locale
                                    : impl.active_locale;
            const auto config = project_font_config(typography_project, locale);
            auto document = core::parse_rich_text(
                !text.active_text_body && text.text && text.text->markup == core::TextMarkup::Plain
                    ? core::escape_rich_text_literal(*body)
                    : *body);
            for (const auto& diagnostic : document.diagnostics)
                add_diagnostic(current_diagnostics, diagnostic.code, diagnostic.message);
            const auto& materials = impl.package->shader_materials();
            std::set<std::string> fonts{config.default_alias, std::string(kSystemFontAlias)};
            std::set<std::string> material_ids;
            if (const auto base = config.locale_styles.find(locale);
                base != config.locale_styles.end())
                impl.append_text_style_material(current, &base->second, current_diagnostics);
            if (materials) {
                for (const auto& diagnostic :
                     resolve_active_text_material_occurrences(*materials, document))
                    if (diagnostic.severity == MaterialDiagnosticSeverity::Error)
                        add_diagnostic(current_diagnostics, "assets.active_text_material_invalid",
                                       diagnostic.message);
            }
            for (const auto& run : document.runs) {
                if (run.icon) {
                    // Dynamic Lua may produce an icon which was not packaged. Do not
                    // block presentation publication on an unavailable optional image.
                    const auto* asset = impl.find_asset(run.icon->asset_id);
                    if (asset && asset->kind == core::compiled::AssetKind::Image)
                        impl.append_asset(current, run.icon->asset_id,
                                          core::compiled::AssetKind::Image, current_diagnostics,
                                          "ActiveText icon");
                    else
                        result.unavailable_text_icons.insert(run.icon->asset_id);
                }
                if (!run.style.font_alias.empty())
                    fonts.insert(run.style.font_alias);
                else if (const auto* style = config.named_style(run.style.style_id))
                    fonts.insert(style->font_family.text());
                if (!run.style.material_id.empty())
                    material_ids.insert(run.style.material_id);
                else if (const auto* style = config.named_style(run.style.style_id))
                    impl.append_text_style_material(current, style, current_diagnostics);
            }
            for (const auto& alias : fonts) {
                if (alias != kSystemFontAlias && alias != kSystemFontDisplayName &&
                    alias != "runtime-ui" &&
                    std::ranges::none_of(config.families, [&](const auto& family) {
                        return family.alias == alias;
                    })) {
                    add_diagnostic(current_diagnostics, "assets.active_text_font_unknown",
                                   "ActiveText references unknown font family '" + alias + "'");
                    continue;
                }
                const auto canonical_alias =
                    alias == kSystemFontDisplayName || alias == "runtime-ui"
                        ? std::string(kSystemFontAlias)
                        : alias;
                FontAssetRequest request{.alias = canonical_alias,
                                         .source_path = std::nullopt,
                                         .style = TextFontRegular};
                current.add({.request = request,
                             .cache_key = make_font_cache_key(request, impl.source_generation)});
            }
            for (const auto& id : material_ids) {
                auto parsed = core::MaterialId::create(id);
                if (!parsed) {
                    add_diagnostic(current_diagnostics, "assets.active_text_material_invalid",
                                   "ActiveText references invalid Material ID '" + id + "'");
                    continue;
                }
                impl.append_material(current, *parsed.value_if(), current_diagnostics,
                                     "ActiveText");
            }
        }
        if (snapshot->stages) {
            const auto& project = m_index.m_impl->package->project();
            const auto* graph = project.feature_contract();
            if (graph)
                m_index.m_impl->append_spatial_resources(
                    current, graph->mounted_readiness(*snapshot->stages), current_diagnostics);
            m_index.m_impl->append_stage_text_materials(current, *snapshot->stages,
                                                        current_diagnostics);
            std::set<core::FeatureDependency> demand;
            // The graph supplies resource closure. Occurrence attachments supply
            // realization details such as alpha coverage and owner visibility.
            const auto append_application = [&](const core::compiled::MaterialApplication& material,
                                                bool authored) {
                if (graph && authored) {
                    demand.insert(material.material);
                    for (const auto& texture : material.textures) {
                        demand.insert(texture.source);
                        m_index.m_impl->append_material_texture_realization(
                            current, material.material, texture.name, texture.source);
                    }
                    return;
                }
                m_index.m_impl->append_material(current, material.material, current_diagnostics,
                                                "mounted Stage Material");
                m_index.m_impl->append_material_textures(current, material.material,
                                                         material.textures, current_diagnostics,
                                                         "mounted Stage Material texture");
            };
            for (const auto& stage : snapshot->stages->stages) {
                const bool authored =
                    project.spatial() && project.spatial()->stages.contains(stage.stage);
                // A mounted but hidden Room/Scene need not realize a second set
                // of resources. A Render Surface output is a producer, not a
                // hidden viewport.
                const bool realizes = std::ranges::any_of(stage.outputs, [](const auto& output) {
                    const auto* viewport = std::get_if<core::ViewportOutput>(&output.target);
                    return !viewport || viewport->visible;
                });
                if (!realizes)
                    continue;
                for (const auto& output : stage.outputs) {
                    const auto* viewport = std::get_if<core::ViewportOutput>(&output.target);
                    if (!viewport || viewport->visible)
                        for (const auto& pass : output.postprocess)
                            append_application(pass, authored);
                }
                std::map<core::StageOccurrenceId, bool> visible;
                for (const auto& node : stage.nodes) {
                    const auto parent = node.parent ? visible.find(*node.parent) : visible.end();
                    const bool shown =
                        node.visible &&
                        (!node.parent || (parent != visible.end() && parent->second));
                    visible.emplace(node.occurrence, shown);
                    if (!shown)
                        continue;
                    if (node.flatten_material)
                        append_application(*node.flatten_material, authored);
                    const bool sample_alpha =
                        std::ranges::any_of(node.attachments, [](const auto& attachment) {
                            const auto* region = std::get_if<core::InputRegion>(&attachment);
                            return region && region->admits_input && region->sample_visual_alpha;
                        });
                    for (const auto& attachment : node.attachments) {
                        if (const auto* visual = std::get_if<core::Visual>(&attachment)) {
                            if (visual->source)
                                m_index.m_impl->append_visual(current, *visual->source,
                                                              current_diagnostics,
                                                              "mounted Stage Visual", sample_alpha);
                            if (visual->material)
                                append_application(*visual->material, authored);
                            // Stage lowering carries every Character choreography sample
                            // as a Sprite track. Pin replacement resources before any
                            // automatic or finite track can become active.
                            for (const auto& track : visual->tracks)
                                for (const auto& frame : track.frames) {
                                    if (frame.source)
                                        m_index.m_impl->append_visual(
                                            current, *frame.source, current_diagnostics,
                                            "mounted Stage Sprite track", sample_alpha);
                                    if (frame.material)
                                        append_application(*frame.material, authored);
                                }
                        } else if (const auto* region =
                                       std::get_if<core::InputRegion>(&attachment)) {
                            if (const auto* highlight =
                                    std::get_if<core::compiled::MaterialHotspotHighlight>(
                                        &region->highlight))
                                m_index.m_impl->append_material_textures(
                                    current, highlight->material, highlight->material_textures,
                                    current_diagnostics, "mounted Input Region highlight texture");
                            if (region->admits_input && region->alpha_mask &&
                                !region->sample_visual_alpha)
                                m_index.m_impl->append_asset(
                                    current, *region->alpha_mask, core::compiled::AssetKind::Image,
                                    current_diagnostics, "mounted Stage Input Region mask",
                                    !region->uses_explicit_mask_coverage(),
                                    region->uses_explicit_mask_coverage());
                        } else if (const auto* layout =
                                       std::get_if<core::LayoutSurface>(&attachment)) {
                            m_index.m_impl->append_layout(current, layout->layout,
                                                          current_diagnostics,
                                                          "mounted Stage LayoutSurface");
                            if (layout->material)
                                append_application(*layout->material, authored);
                        } else if (const auto* compositing =
                                       std::get_if<core::Compositing>(&attachment)) {
                            if (compositing->emission && compositing->emission->mask)
                                m_index.m_impl->append_asset(
                                    current, compositing->emission->mask->image,
                                    core::compiled::AssetKind::Image, current_diagnostics,
                                    "mounted Stage Emission Mask");
                            if (compositing->mask && compositing->mask->image())
                                m_index.m_impl->append_asset(current, *compositing->mask->image(),
                                                             core::compiled::AssetKind::Image,
                                                             current_diagnostics,
                                                             "mounted Stage Visual Mask");
                        } else if (const auto* deformation =
                                       std::get_if<core::Deformation>(&attachment)) {
                            if (deformation->influence)
                                m_index.m_impl->append_asset(current, deformation->influence->image,
                                                             core::compiled::AssetKind::Image,
                                                             current_diagnostics,
                                                             "mounted Stage deformation influence");
                        } else if (const auto* mesh = std::get_if<core::Mesh>(&attachment)) {
                            if (mesh->texture)
                                m_index.m_impl->append_asset(
                                    current, *mesh->texture, core::compiled::AssetKind::Image,
                                    current_diagnostics, "mounted Stage Mesh texture",
                                    sample_alpha);
                            if (mesh->material)
                                append_application(*mesh->material, authored);
                        } else if (const auto* emitter =
                                       std::get_if<core::ParticleEmitter>(&attachment)) {
                            append_application(emitter->process_material, authored);
                            append_application(emitter->draw_material, authored);
                        } else if (const auto* model = std::get_if<core::Model>(&attachment)) {
                            for (const auto& [slot, override] : model->material_overrides) {
                                (void)slot;
                                if (override.application)
                                    append_application(*override.application, authored);
                            }
                        }
                    }
                }
            }
            if (!demand.empty()) {
                const std::vector<core::FeatureDependency> roots(demand.begin(), demand.end());
                m_index.m_impl->append_spatial_resources(current, graph->runtime_demand(roots),
                                                         current_diagnostics);
            }
        }
        if (snapshot->stages) {
            const auto displayed = core::displayed_stage_mounts(*snapshot->stages);
            for (const auto& stage : snapshot->stages->stages) {
                if (!displayed.contains(stage.key))
                    continue;
                for (const auto& node : stage.nodes) {
                    const auto binding = snapshot->stages->semantic_bindings.find(node.key);
                    if (binding == snapshot->stages->semantic_bindings.end())
                        continue;
                    const auto* interactable =
                        std::get_if<core::StageInteractableBinding>(&binding->second);
                    if (!interactable || !interactable->enabled ||
                        !core::stage_node_visible(stage, node))
                        continue;
                    const auto definition =
                        m_index.m_impl->interactables.find(interactable->interactable);
                    if (definition != m_index.m_impl->interactables.end())
                        m_index.m_impl->append_interactable_hotspots(
                            current, interactable->interactable, *definition->second,
                            current_diagnostics);
                }
            }
        }
        if (snapshot->current_room) {
            if (const auto room = m_index.m_impl->rooms.find(*snapshot->current_room);
                room != m_index.m_impl->rooms.end()) {
                m_index.m_impl->append_room_hotspots(current, *room->second, current_diagnostics);
            }
        }
        for (const auto& layout : snapshot->layouts)
            m_index.m_impl->append_layout(current, layout.layout, current_diagnostics,
                                          "current mounted Layout");
        for (const auto& effect : snapshot->postprocess_effects) {
            if (!effect.visible)
                continue;
            m_index.m_impl->append_material(current, effect.material, current_diagnostics,
                                            "current postprocess effect");
            m_index.m_impl->append_material_textures(current, effect.material,
                                                     effect.material_textures, current_diagnostics,
                                                     "current postprocess Material texture");
        }
        for (const auto& audio : snapshot->desired_audio)
            if (!audio.dormant())
                m_index.m_impl->append_audio(current, audio.asset, audio.purpose,
                                             current_diagnostics, "current desired audio");
        // A hidden Stage still plays, so this does not share the drawing walk above.
        if (snapshot->stages)
            for (const auto& stage : snapshot->stages->stages)
                for (const auto& node : stage.nodes) {
                    if (const auto* source = core::stage_audio_source(node.attachments);
                        source && source->playing)
                        m_index.m_impl->append_audio(current, source->asset, source->purpose,
                                                     current_diagnostics, "mounted Audio Source");
                    if (const auto audible = core::audible_stage_video(node.attachments))
                        m_index.m_impl->append_soundtrack(current, *audible->video,
                                                          current_diagnostics);
                }
    }
    for (const auto role : context.required_system_layouts) {
        const auto found = std::find_if(
            m_index.m_impl->package->project().settings().system_layouts.begin(),
            m_index.m_impl->package->project().settings().system_layouts.end(),
            [&](const core::compiled::SystemLayout& candidate) { return candidate.role == role; });
        if (found != m_index.m_impl->package->project().settings().system_layouts.end() &&
            found->layout) {
            m_index.m_impl->append_layout(current, *found->layout, current_diagnostics,
                                          "required system Layout");
        }
    }
    result.requests = current.take();
    result.deferred_videos = current.take_deferred_videos();
    if (context.current_presentation && context.current_presentation->stages)
        collect_package_models(result, *m_index.m_impl, *context.current_presentation->stages);
    core::append_diagnostics(result.diagnostics, std::move(current_diagnostics));
    return result;
}

PrefetchPlan resolve_flow_prediction(const StructuredAssetDependencyIndex& index,
                                     const runtime::FlowPredictionProjection& projection)
{
    PrefetchPlan plan;
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    plan.opaque_frontiers = projection.opaque_frontiers;
#endif
    plan.diagnostics = projection.diagnostics;
    struct SeenCandidateState {
        std::size_t candidate_index = 0;
        bool retain_alpha_coverage = false;
    };
    std::map<CacheIdentity, SeenCandidateState> seen;
    auto append_descriptor = [&](const StructuredAssetRequestDescriptor& descriptor,
                                 const runtime::FlowPredictionProjectionEntry& projected) {
        const auto incoming_prediction =
            projected.confidence == runtime::FlowPredictionConfidence::Expected
                ? PrefetchPredictionKind::ExpectedNext
                : PrefetchPredictionKind::PossibleNext;
        const auto identity = identity_of(descriptor.cache_key);
        const bool retain_alpha_coverage = descriptor_retain_alpha_coverage(descriptor);
        const auto [existing, inserted] = seen.try_emplace(
            identity, SeenCandidateState{.candidate_index = plan.candidates.size(),
                                         .retain_alpha_coverage = retain_alpha_coverage});
        if (inserted && plan.candidates.size() >= prefetch_plan_structural_ceiling) {
            seen.erase(identity);
            plan.structural_limit_reached = true;
            return;
        }
        if (!inserted) {
            auto& candidate = plan.candidates[existing->second.candidate_index];
            const auto rank = [](std::size_t distance, PrefetchPredictionKind prediction,
                                 std::size_t order, std::size_t priority) {
                return std::tuple{
                    distance, prediction == PrefetchPredictionKind::ExpectedNext ? 0u : 1u,
                    prediction == PrefetchPredictionKind::ExpectedNext ? order : 0u, priority};
            };
            if (rank(projected.execution_distance, incoming_prediction, projected.execution_order,
                     projected.dependency_priority) <
                rank(candidate.execution_distance, candidate.prediction, candidate.execution_order,
                     candidate.dependency_priority)) {
                candidate.prediction = incoming_prediction;
                candidate.execution_distance = projected.execution_distance;
                candidate.execution_order = projected.execution_order;
                candidate.dependency_priority = projected.dependency_priority;
            }
            bool cost_changed = false;
            if (retain_alpha_coverage && !existing->second.retain_alpha_coverage) {
                existing->second.retain_alpha_coverage = true;
                if (auto* texture =
                        std::get_if<TextureAssetRequest>(&candidate.descriptor.request)) {
                    texture->retain_alpha_coverage = true;
                    cost_changed = true;
                }
            }
            if (std::find(candidate.provenance.begin(), candidate.provenance.end(),
                          projected.provenance) == candidate.provenance.end())
                candidate.provenance.push_back(projected.provenance);
            if (cost_changed) {
                const auto estimated = index.m_impl->estimate_cost(candidate.descriptor);
                candidate.estimated_cost = estimated.cost;
                candidate.cost_estimate = estimated.kind;
            }
            return;
        }
        const auto estimated = index.m_impl->estimate_cost(descriptor);
        plan.candidates.push_back({.descriptor = descriptor,
                                   .prediction = incoming_prediction,
                                   .execution_distance = projected.execution_distance,
                                   .execution_order = projected.execution_order,
                                   .dependency_priority = projected.dependency_priority,
                                   .estimated_cost = estimated.cost,
                                   .cost_estimate = estimated.kind,
                                   .provenance = {projected.provenance}});
    };

    struct CachedSemanticExpansion {
        std::vector<StructuredAssetRequestDescriptor> descriptors;
        core::Diagnostics diagnostics;
    };
    using CharacterDependencyKey =
        std::tuple<core::CharacterId, std::optional<core::CharacterPresentationProfileId>,
                   std::optional<core::CharacterPoseId>, std::optional<core::CharacterExpressionId>,
                   std::optional<core::CharacterAppearanceId>>;
    using AudioDependencyKey = std::pair<core::AssetId, core::compiled::AudioPurpose>;

    std::map<CharacterDependencyKey, CachedSemanticExpansion> character_cache;
    std::unordered_map<core::LayoutId, CachedSemanticExpansion> layout_cache;
    std::unordered_map<core::MaterialId, CachedSemanticExpansion> material_cache;
    std::unordered_map<core::RoomId, CachedSemanticExpansion> room_cache;
    std::map<AudioDependencyKey, CachedSemanticExpansion> audio_cache;

    auto emit_cached = [&](const CachedSemanticExpansion& cached,
                           const runtime::FlowPredictionProjectionEntry& projected) {
        core::append_diagnostics(plan.diagnostics, cached.diagnostics);
        for (const auto& descriptor : cached.descriptors) {
            append_descriptor(descriptor, projected);
            if (plan.structural_limit_reached)
                break;
        }
    };

    for (const auto& projected : projection.entries) {
        if (plan.structural_limit_reached)
            break;
        if (const auto* character_dependency =
                std::get_if<core::compiled::FlowPredictionCharacterDependency>(
                    &projected.dependency)) {
            CharacterDependencyKey key{
                character_dependency->character, character_dependency->profile_id,
                character_dependency->pose_id, character_dependency->expression_id,
                character_dependency->appearance_id};
            auto [it, inserted] = character_cache.try_emplace(std::move(key));
            if (inserted) {
                DescriptorAccumulator semantic_descriptors;
                index.m_impl->append_character(
                    semantic_descriptors, character_dependency->character,
                    character_dependency->profile_id, character_dependency->pose_id,
                    character_dependency->expression_id, character_dependency->appearance_id,
                    it->second.diagnostics, "Flow Prediction Character");
                it->second.descriptors = semantic_descriptors.take();
            }
            emit_cached(it->second, projected);
            continue;
        }
        if (const auto* layout_dependency =
                std::get_if<core::compiled::FlowPredictionLayoutDependency>(
                    &projected.dependency)) {
            auto [it, inserted] = layout_cache.try_emplace(layout_dependency->layout);
            if (inserted) {
                DescriptorAccumulator semantic_descriptors;
                index.m_impl->append_layout(semantic_descriptors, layout_dependency->layout,
                                            it->second.diagnostics, "Flow Prediction Layout");
                it->second.descriptors = semantic_descriptors.take();
            }
            emit_cached(it->second, projected);
            continue;
        }
        if (const auto* material_dependency =
                std::get_if<core::compiled::FlowPredictionMaterialDependency>(
                    &projected.dependency)) {
            auto [it, inserted] = material_cache.try_emplace(material_dependency->material);
            if (inserted) {
                DescriptorAccumulator semantic_descriptors;
                index.m_impl->append_material(semantic_descriptors, material_dependency->material,
                                              it->second.diagnostics, "Flow Prediction Material");
                it->second.descriptors = semantic_descriptors.take();
            }
            emit_cached(it->second, projected);
            continue;
        }
        if (const auto* room_dependency =
                std::get_if<core::compiled::FlowPredictionRoomDependency>(&projected.dependency)) {
            auto [it, inserted] = room_cache.try_emplace(room_dependency->room);
            if (inserted) {
                DescriptorAccumulator room_descriptors;
                index.m_impl->append_room(room_descriptors, room_dependency->room,
                                          it->second.diagnostics);
                it->second.descriptors = room_descriptors.take();
            }
            emit_cached(it->second, projected);
            continue;
        }
        if (const auto* audio_dependency =
                std::get_if<core::compiled::FlowPredictionAudioDependency>(&projected.dependency)) {
            AudioDependencyKey key{audio_dependency->asset, audio_dependency->purpose};
            auto [it, inserted] = audio_cache.try_emplace(std::move(key));
            if (inserted) {
                DescriptorAccumulator semantic_descriptors;
                index.m_impl->append_audio(semantic_descriptors, audio_dependency->asset,
                                           audio_dependency->purpose, it->second.diagnostics,
                                           "Flow Prediction Audio");
                it->second.descriptors = semantic_descriptors.take();
            }
            emit_cached(it->second, projected);
            continue;
        }

        const auto* asset_dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&projected.dependency);
        if (!asset_dependency)
            continue;
        const auto* asset = index.m_impl->find_asset(asset_dependency->asset);
        if (!asset) {
            add_diagnostic(plan.diagnostics, "assets.flow_prediction_missing_asset",
                           "Flow Prediction dependency references missing Asset '" +
                               asset_dependency->asset.text() + "'");
            continue;
        }

        // The cinematic host prepares its own movies.
        if (asset->kind == core::compiled::AssetKind::Video)
            continue;

        std::optional<StructuredAssetRequestDescriptor> descriptor;
        if (asset->kind == core::compiled::AssetKind::Image)
            descriptor = texture_descriptor(*asset, index.m_impl->source_generation);
        else if (asset->kind == core::compiled::AssetKind::Font)
            descriptor = font_descriptor(*asset, index.m_impl->source_generation);
        else if (asset->kind == core::compiled::AssetKind::Model) {
            ModelAssetRequest request{.path = logical_project_path(asset->path)};
            descriptor = StructuredAssetRequestDescriptor{
                .request = request,
                .cache_key = make_model_cache_key(request, index.m_impl->source_generation)};
        } else if (asset->kind == core::compiled::AssetKind::Audio) {
            AudioAssetRequest request{.path = logical_project_path(asset->path),
                                      .mode = AudioLoadMode::Auto,
                                      .kind = AudioClipKind::Auto};
            descriptor = StructuredAssetRequestDescriptor{
                .request = request,
                .cache_key = make_audio_cache_key(request, index.m_impl->source_generation)};
        } else {
            add_diagnostic(plan.diagnostics, "assets.flow_prediction_unsupported_asset_kind",
                           "Flow Prediction Asset '" + asset_dependency->asset.text() +
                               "' does not yet have a tracer-bullet request mapping",
                           core::ErrorSeverity::Info);
            continue;
        }

        append_descriptor(std::move(*descriptor), projected);
    }
    return plan;
}

struct PrefetchPlanner::Impl {
    explicit Impl(AssetManager& manager) : assets(&manager) {}

    struct Interest {
        PrefetchCandidate candidate;
        PrefetchTicket ticket;
    };

    AssetManager* assets;
    std::optional<PrefetchGenerationId> generation;
    std::vector<Interest> plan_interests;
};

namespace {

[[nodiscard]] AssetCacheKey descriptor_cache_key(const StructuredAssetRequest& request,
                                                 AssetSourceGeneration generation)
{
    return std::visit(
        [&](const auto& value) -> AssetCacheKey {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, FontAssetRequest>)
                return make_font_cache_key(value, generation);
            else if constexpr (std::is_same_v<T, TextureAssetRequest>)
                return make_texture_cache_key(value, generation);
            else if constexpr (std::is_same_v<T, ModelAssetRequest>)
                return make_model_cache_key(value, generation);
            else if constexpr (std::is_same_v<T, HotspotMaskAssetRequest>)
                return make_hotspot_mask_cache_key(value, generation);
            else if constexpr (std::is_same_v<T, ShaderProgramAssetRequest>)
                return make_shader_program_cache_key(value, generation);
            else if constexpr (std::is_same_v<T, MaterialAssetRequest>)
                return make_material_cache_key(value, generation);
            else
                return make_audio_cache_key(value, generation);
        },
        request);
}

[[nodiscard]] core::Result<PrefetchTicket, core::Diagnostic>
dispatch_prefetch(AssetManager& assets, const StructuredAssetRequest& request,
                  PrefetchGenerationId generation) noexcept
{
    return std::visit(
        [&](const auto& value) -> core::Result<PrefetchTicket, core::Diagnostic> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, FontAssetRequest>)
                return assets.prefetch_font(value, generation);
            else if constexpr (std::is_same_v<T, TextureAssetRequest>)
                return assets.prefetch_texture(value, generation);
            else if constexpr (std::is_same_v<T, ModelAssetRequest>)
                return assets.prefetch_model(value, generation);
            else if constexpr (std::is_same_v<T, HotspotMaskAssetRequest>)
                return assets.prefetch_hotspot_mask(value, generation);
            else if constexpr (std::is_same_v<T, ShaderProgramAssetRequest>)
                return assets.prefetch_shader_program(value, generation);
            else if constexpr (std::is_same_v<T, MaterialAssetRequest>)
                return assets.prefetch_material(value, generation);
            else
                return assets.prefetch_audio(value, generation);
        },
        request);
}

[[nodiscard]] unsigned prediction_rank(PrefetchPredictionKind prediction) noexcept
{
    return prediction == PrefetchPredictionKind::ExpectedNext ? 0u : 1u;
}

[[nodiscard]] std::size_t execution_order_rank(const PrefetchCandidate& candidate) noexcept
{
    // Alternative branches at the same semantic distance are peers. Their traversal order is an
    // implementation detail and must not turn authored/DFS branch order into a prediction score.
    return candidate.prediction == PrefetchPredictionKind::ExpectedNext ? candidate.execution_order
                                                                        : 0u;
}

[[nodiscard]] std::uint64_t planning_cost_score(const ResidencyCost& cost) noexcept
{
    return saturating_add(saturating_add(cost.prepared_cpu_bytes, cost.gpu_bytes),
                          cost.audio_bytes);
}

[[nodiscard]] bool candidate_rank_less(const PrefetchCandidate& left,
                                       const PrefetchCandidate& right) noexcept
{
    return std::tuple{left.execution_distance,
                      prediction_rank(left.prediction),
                      execution_order_rank(left),
                      left.dependency_priority,
                      planning_cost_score(left.estimated_cost),
                      left.descriptor.cache_key.stable_identity} <
           std::tuple{right.execution_distance,
                      prediction_rank(right.prediction),
                      execution_order_rank(right),
                      right.dependency_priority,
                      planning_cost_score(right.estimated_cost),
                      right.descriptor.cache_key.stable_identity};
}

void add_planning_cost(ResidencyCost& current, const ResidencyCost& added) noexcept
{
    current.source_bytes = saturating_add(current.source_bytes, added.source_bytes);
    current.prepared_cpu_bytes =
        saturating_add(current.prepared_cpu_bytes, added.prepared_cpu_bytes);
    current.gpu_bytes = saturating_add(current.gpu_bytes, added.gpu_bytes);
    current.audio_bytes = saturating_add(current.audio_bytes, added.audio_bytes);
    current.temporary_bytes = saturating_add(current.temporary_bytes, added.temporary_bytes);
}

void subtract_planning_cost(ResidencyCost& current, const ResidencyCost& removed) noexcept
{
    const auto subtract = [](std::uint64_t value, std::uint64_t amount) {
        return value > amount ? value - amount : 0;
    };
    current.source_bytes = subtract(current.source_bytes, removed.source_bytes);
    current.prepared_cpu_bytes = subtract(current.prepared_cpu_bytes, removed.prepared_cpu_bytes);
    current.gpu_bytes = subtract(current.gpu_bytes, removed.gpu_bytes);
    current.audio_bytes = subtract(current.audio_bytes, removed.audio_bytes);
    current.temporary_bytes = subtract(current.temporary_bytes, removed.temporary_bytes);
}

[[nodiscard]] ResidencyCost positive_cost_difference(const ResidencyCost& newer,
                                                     const ResidencyCost& older) noexcept
{
    const auto difference = [](std::uint64_t next, std::uint64_t previous) {
        return next > previous ? next - previous : 0;
    };
    return {.source_bytes = difference(newer.source_bytes, older.source_bytes),
            .prepared_cpu_bytes = difference(newer.prepared_cpu_bytes, older.prepared_cpu_bytes),
            .gpu_bytes = difference(newer.gpu_bytes, older.gpu_bytes),
            .audio_bytes = difference(newer.audio_bytes, older.audio_bytes),
            .temporary_bytes = difference(newer.temporary_bytes, older.temporary_bytes)};
}

void merge_cost_upper_bound(ResidencyCost& target, const ResidencyCost& value) noexcept
{
    target.source_bytes = std::max(target.source_bytes, value.source_bytes);
    target.prepared_cpu_bytes = std::max(target.prepared_cpu_bytes, value.prepared_cpu_bytes);
    target.gpu_bytes = std::max(target.gpu_bytes, value.gpu_bytes);
    target.audio_bytes = std::max(target.audio_bytes, value.audio_bytes);
    target.temporary_bytes = std::max(target.temporary_bytes, value.temporary_bytes);
}

[[nodiscard]] bool descriptor_satisfies(const StructuredAssetRequestDescriptor& retained,
                                        const StructuredAssetRequestDescriptor& requested) noexcept
{
    if (retained.cache_key != requested.cache_key)
        return false;
    const auto* retained_texture = std::get_if<TextureAssetRequest>(&retained.request);
    const auto* requested_texture = std::get_if<TextureAssetRequest>(&requested.request);
    if (retained_texture != nullptr && requested_texture != nullptr)
        return !requested_texture->retain_alpha_coverage || retained_texture->retain_alpha_coverage;
    return retained.request.index() == requested.request.index();
}

[[nodiscard]] bool
same_provenance_set(const std::vector<runtime::FlowPredictionProvenance>& left,
                    const std::vector<runtime::FlowPredictionProvenance>& right) noexcept
{
    if (left == right)
        return true;
    if (left.size() != right.size())
        return false;
    return std::all_of(left.begin(), left.end(), [&](const auto& item) {
        return std::find(right.begin(), right.end(), item) != right.end();
    });
}

[[nodiscard]] bool same_candidate(const PrefetchCandidate& left,
                                  const PrefetchCandidate& right) noexcept
{
    return left.descriptor.cache_key == right.descriptor.cache_key &&
           descriptor_satisfies(left.descriptor, right.descriptor) &&
           descriptor_satisfies(right.descriptor, left.descriptor) &&
           left.prediction == right.prediction &&
           left.execution_distance == right.execution_distance &&
           left.execution_order == right.execution_order &&
           left.dependency_priority == right.dependency_priority &&
           left.estimated_cost == right.estimated_cost &&
           left.cost_estimate == right.cost_estimate &&
           same_provenance_set(left.provenance, right.provenance);
}

void merge_descriptor_capability(StructuredAssetRequestDescriptor& target,
                                 const StructuredAssetRequestDescriptor& source) noexcept
{
    auto* target_texture = std::get_if<TextureAssetRequest>(&target.request);
    const auto* source_texture = std::get_if<TextureAssetRequest>(&source.request);
    if (target_texture != nullptr && source_texture != nullptr)
        target_texture->retain_alpha_coverage |= source_texture->retain_alpha_coverage;
}

struct NormalizedPlan {
    std::vector<PrefetchCandidate> candidates;
    bool structural_limit_reached = false;
};

[[nodiscard]] NormalizedPlan normalize_plan(const PrefetchPlan& plan)
{
    NormalizedPlan result;
    std::map<CacheIdentity, std::size_t> positions;
    for (const auto& candidate : plan.candidates) {
        const auto identity = identity_of(candidate.descriptor.cache_key);
        const auto [found, inserted] = positions.try_emplace(identity, result.candidates.size());
        if (inserted) {
            if (result.candidates.size() >= prefetch_plan_structural_ceiling) {
                positions.erase(found);
                result.structural_limit_reached = true;
                break;
            }
            result.candidates.push_back(candidate);
            continue;
        }

        auto& current = result.candidates[found->second];
        const bool incoming_better = candidate_rank_less(candidate, current);
        merge_descriptor_capability(current.descriptor, candidate.descriptor);
        if (incoming_better) {
            current.prediction = candidate.prediction;
            current.execution_distance = candidate.execution_distance;
            current.execution_order = candidate.execution_order;
            current.dependency_priority = candidate.dependency_priority;
        }
        merge_cost_upper_bound(current.estimated_cost, candidate.estimated_cost);
        if (candidate.cost_estimate == PrefetchCostEstimateKind::Conservative)
            current.cost_estimate = PrefetchCostEstimateKind::Conservative;
        for (const auto& provenance : candidate.provenance) {
            if (std::find(current.provenance.begin(), current.provenance.end(), provenance) ==
                current.provenance.end())
                current.provenance.push_back(provenance);
        }
    }
    std::stable_sort(result.candidates.begin(), result.candidates.end(), candidate_rank_less);
    return result;
}

} // namespace

bool equivalent_prefetch_plans(const PrefetchPlan& left, const PrefetchPlan& right) noexcept
{
    if (left.structural_limit_reached == right.structural_limit_reached &&
        left.candidates.size() == right.candidates.size() &&
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        left.opaque_frontiers == right.opaque_frontiers &&
#endif
        std::equal(left.candidates.begin(), left.candidates.end(), right.candidates.begin(),
                   same_candidate))
        return true;
    auto normalized_left = normalize_plan(left);
    auto normalized_right = normalize_plan(right);
    const bool left_structural_limit =
        left.structural_limit_reached || normalized_left.structural_limit_reached;
    const bool right_structural_limit =
        right.structural_limit_reached || normalized_right.structural_limit_reached;
    if (left_structural_limit != right_structural_limit ||
        normalized_left.candidates.size() != normalized_right.candidates.size())
        return false;
    for (std::size_t index = 0; index < normalized_left.candidates.size(); ++index) {
        if (!same_candidate(normalized_left.candidates[index], normalized_right.candidates[index]))
            return false;
    }
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    if (left.opaque_frontiers.size() != right.opaque_frontiers.size())
        return false;
    for (const auto& frontier : left.opaque_frontiers) {
        if (std::find(right.opaque_frontiers.begin(), right.opaque_frontiers.end(), frontier) ==
            right.opaque_frontiers.end())
            return false;
    }
#endif
    return true;
}

PrefetchPlanner::PrefetchPlanner(AssetManager& assets) noexcept
    : m_impl(std::make_unique<Impl>(assets))
{
}

PrefetchPlanner::~PrefetchPlanner() = default;
PrefetchPlanner::PrefetchPlanner(PrefetchPlanner&&) noexcept = default;
PrefetchPlanner& PrefetchPlanner::operator=(PrefetchPlanner&&) noexcept = default;

bool PrefetchPlanner::would_exhaust_warm_budget_on_owner(const PrefetchPlan& plan) const noexcept
{
    auto normalized = normalize_plan(plan);
    const auto& candidates = normalized.candidates;

    std::set<CacheIdentity> next_identities;
    for (const auto& candidate : candidates)
        next_identities.insert(identity_of(candidate.descriptor.cache_key));

    std::map<CacheIdentity, std::size_t> previous_by_identity;
    for (std::size_t index = 0; index < m_impl->plan_interests.size(); ++index)
        previous_by_identity.emplace(
            identity_of(m_impl->plan_interests[index].candidate.descriptor.cache_key), index);

    const auto residency = m_impl->assets->prefetch_planning_residency_on_owner();
    ResidencyCost planned_warm = residency.warm;
    for (const auto& interest : m_impl->plan_interests) {
        const auto identity = identity_of(interest.candidate.descriptor.cache_key);
        const auto classification = m_impl->assets->prefetch_residency_class_on_owner(
            interest.candidate.descriptor.cache_key);
        if (!next_identities.contains(identity)) {
            // Replacement destroys this planner's obsolete ticket after the new generation is
            // attached. Budget the eventual reconciled interest set rather than treating stale
            // Warm work as permanently occupying the next plan's allowance.
            if (classification == ResidencyClass::Warm)
                subtract_planning_cost(planned_warm, interest.candidate.estimated_cost);
            continue;
        }
        if (classification != ResidencyClass::Warm)
            add_planning_cost(planned_warm, interest.candidate.estimated_cost);
    }

    const auto previous_for = [&](const PrefetchCandidate& candidate) -> const Impl::Interest* {
        const auto found = previous_by_identity.find(identity_of(candidate.descriptor.cache_key));
        return found == previous_by_identity.end() ? nullptr
                                                   : &m_impl->plan_interests[found->second];
    };
    const auto additional_cost = [&](const PrefetchCandidate& candidate) {
        if (m_impl->assets->prefetch_residency_class_on_owner(candidate.descriptor.cache_key) ==
            ResidencyClass::Warm)
            return ResidencyCost{};
        if (const auto* previous = previous_for(candidate))
            return positive_cost_difference(candidate.estimated_cost,
                                            previous->candidate.estimated_cost);
        return candidate.estimated_cost;
    };

    bool uses_prepared_cpu = false;
    bool uses_gpu = false;
    bool uses_audio = false;
    for (const auto& candidate : candidates) {
        if (const auto* previous = previous_for(candidate);
            previous != nullptr &&
            descriptor_satisfies(previous->candidate.descriptor, candidate.descriptor))
            continue;
        const auto added = additional_cost(candidate);
        uses_prepared_cpu |= added.prepared_cpu_bytes != 0;
        uses_gpu |= added.gpu_bytes != 0;
        uses_audio |= added.audio_bytes != 0;
        if (!prefetch_fits_warm_budget(planned_warm, added, residency.policy.budget))
            continue;
        add_planning_cost(planned_warm, added);
    }
    const auto allowance = prefetch_allowance_cost(residency.policy.budget);
    const bool uses_budgeted_memory = uses_prepared_cpu || uses_gpu || uses_audio;
    return uses_budgeted_memory &&
           (!uses_prepared_cpu ||
            planned_warm.prepared_cpu_bytes >= allowance.prepared_cpu_bytes) &&
           (!uses_gpu || planned_warm.gpu_bytes >= allowance.gpu_bytes) &&
           (!uses_audio || planned_warm.audio_bytes >= allowance.audio_bytes);
}

core::Result<PrefetchSubmissionReport, core::Diagnostic>
PrefetchPlanner::replace_generation_on_owner(const PrefetchPlan& plan) noexcept
{
    auto allocated = m_impl->assets->create_prefetch_generation_on_owner();
    if (!allocated)
        return core::Result<PrefetchSubmissionReport, core::Diagnostic>::failure(allocated.error());

    PrefetchSubmissionReport report;
    report.generation = *allocated.value_if();
    auto normalized = normalize_plan(plan);
    auto& candidates = normalized.candidates;
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    report.ranked_candidates = candidates;
    report.opaque_frontiers = plan.opaque_frontiers;
#endif
    for (const auto& candidate : candidates) {
        if (candidate.prediction == PrefetchPredictionKind::ExpectedNext)
            ++report.expected_count;
        else
            ++report.possible_count;
    }

    std::map<CacheIdentity, std::size_t> previous_by_identity;
    for (std::size_t index = 0; index < m_impl->plan_interests.size(); ++index)
        previous_by_identity.emplace(
            identity_of(m_impl->plan_interests[index].candidate.descriptor.cache_key), index);

    std::set<CacheIdentity> next_identities;
    for (const auto& candidate : candidates)
        next_identities.insert(identity_of(candidate.descriptor.cache_key));

    const auto residency = m_impl->assets->prefetch_planning_residency_on_owner();
    ResidencyCost planned_warm = residency.warm;
    for (const auto& interest : m_impl->plan_interests) {
        const auto identity = identity_of(interest.candidate.descriptor.cache_key);
        const auto classification = m_impl->assets->prefetch_residency_class_on_owner(
            interest.candidate.descriptor.cache_key);
        if (!next_identities.contains(identity)) {
            if (classification == ResidencyClass::Warm)
                subtract_planning_cost(planned_warm, interest.candidate.estimated_cost);
            continue;
        }
        if (classification != ResidencyClass::Warm)
            add_planning_cost(planned_warm, interest.candidate.estimated_cost);
    }

    std::vector<Impl::Interest> next_interests;
    next_interests.reserve(std::min(candidates.size(), prefetch_plan_structural_ceiling));

    const auto previous_for = [&](const PrefetchCandidate& candidate) -> Impl::Interest* {
        const auto found = previous_by_identity.find(identity_of(candidate.descriptor.cache_key));
        if (found == previous_by_identity.end())
            return nullptr;
        return &m_impl->plan_interests[found->second];
    };

    const auto additional_cost = [&](const PrefetchCandidate& candidate) {
        const auto classification =
            m_impl->assets->prefetch_residency_class_on_owner(candidate.descriptor.cache_key);
        if (auto* previous = previous_for(candidate))
            return positive_cost_difference(candidate.estimated_cost,
                                            previous->candidate.estimated_cost);
        if (classification == ResidencyClass::Warm)
            return ResidencyCost{};
        return candidate.estimated_cost;
    };

    const auto remaining_plausibly_fits = [&](std::size_t start) {
        const std::size_t end = std::min(candidates.size(), prefetch_plan_structural_ceiling);
        for (std::size_t index = start; index < end; ++index) {
            const auto& candidate = candidates[index];
            if (auto* previous = previous_for(candidate);
                previous != nullptr &&
                descriptor_satisfies(previous->candidate.descriptor, candidate.descriptor))
                return true;
            if (prefetch_fits_warm_budget(planned_warm, additional_cost(candidate),
                                          residency.policy.budget))
                return true;
        }
        return false;
    };

    const std::size_t candidate_limit = candidates.size();
    report.structural_limit_reached =
        plan.structural_limit_reached || normalized.structural_limit_reached;
    for (std::size_t candidate_index = 0; candidate_index < candidate_limit; ++candidate_index) {
        auto candidate = candidates[candidate_index];
        const auto& descriptor = candidate.descriptor;

        const AssetSourceGeneration current_generation =
            m_impl->assets->source_generation_on_owner();
        if (descriptor.cache_key.source_generation != current_generation) {
            report.failures.push_back(
                {.cache_key = descriptor.cache_key,
                 .prediction = candidate.prediction,
                 .diagnostic = {.code = "assets.prefetch_stale_descriptor",
                                .message = "prefetch descriptor source generation is stale"}});
            continue;
        }
        const AssetCacheKey expected = descriptor_cache_key(descriptor.request, current_generation);
        if (expected != descriptor.cache_key) {
            report.failures.push_back(
                {.cache_key = descriptor.cache_key,
                 .prediction = candidate.prediction,
                 .diagnostic = {
                     .code = "assets.prefetch_descriptor_key_mismatch",
                     .message = "typed prefetch descriptor does not match its derived cache key"}});
            continue;
        }

        if (auto* previous = previous_for(candidate);
            previous != nullptr &&
            descriptor_satisfies(previous->candidate.descriptor, candidate.descriptor) &&
            previous->ticket.replace_generation_on_owner(report.generation)) {
            merge_descriptor_capability(candidate.descriptor, previous->candidate.descriptor);
            merge_cost_upper_bound(candidate.estimated_cost, previous->candidate.estimated_cost);
            const auto retained_entry =
                PrefetchSubmissionEntry{.cache_key = candidate.descriptor.cache_key,
                                        .prediction = candidate.prediction,
                                        .provenance = candidate.provenance};
            next_interests.push_back(
                {.candidate = std::move(candidate), .ticket = std::move(previous->ticket)});
            report.retained_entries.push_back(retained_entry);
            if (retained_entry.prediction == PrefetchPredictionKind::ExpectedNext)
                ++report.expected_retained;
            else
                ++report.possible_retained;
            continue;
        }

        const auto added_cost = additional_cost(candidate);
        if (!prefetch_fits_warm_budget(planned_warm, added_cost, residency.policy.budget)) {
            report.admission_rejections.push_back(
                {.cache_key = descriptor.cache_key,
                 .prediction = candidate.prediction,
                 .estimated_cost = candidate.estimated_cost,
                 .provenance = candidate.provenance,
                 .diagnostic = {.code = "assets.prefetch_plan_warm_budget",
                                .message = "ranked prefetch candidate does not fit the configured "
                                           "Warm residency allowance",
                                .severity = core::ErrorSeverity::Warning}});
            if (!remaining_plausibly_fits(candidate_index + 1)) {
                report.budget_exhausted = true;
                break;
            }
            continue;
        }

        auto submitted = dispatch_prefetch(*m_impl->assets, descriptor.request, report.generation);
        if (!submitted) {
            report.failures.push_back({.cache_key = descriptor.cache_key,
                                       .prediction = candidate.prediction,
                                       .diagnostic = submitted.error()});
            continue;
        }
        add_planning_cost(planned_warm, added_cost);
        next_interests.push_back(
            {.candidate = candidate, .ticket = std::move(*submitted.value_if())});
        report.submitted_entries.push_back({.cache_key = descriptor.cache_key,
                                            .prediction = candidate.prediction,
                                            .provenance = candidate.provenance});
        report.submitted_keys.push_back(descriptor.cache_key);
        if (candidate.prediction == PrefetchPredictionKind::ExpectedNext)
            ++report.expected_submitted;
        else
            ++report.possible_submitted;
    }

    m_impl->generation = report.generation;
    // All newly admitted interests are attached before obsolete Flow interests are released.
    // Equivalent interests above retain their original ticket while the logical generation
    // advances for observability.
    m_impl->plan_interests = std::move(next_interests);
    return core::Result<PrefetchSubmissionReport, core::Diagnostic>::success(std::move(report));
}

void PrefetchPlanner::clear_on_owner() noexcept
{
    m_impl->plan_interests.clear();
    m_impl->generation.reset();
}

std::optional<PrefetchGenerationId> PrefetchPlanner::active_generation_on_owner() const noexcept
{
    return m_impl->generation;
}

std::size_t PrefetchPlanner::retained_ticket_count_on_owner() const noexcept
{
    return m_impl->plan_interests.size();
}

} // namespace noveltea::assets
