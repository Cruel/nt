#include "render/bgfx/bgfx_typed_asset_loader.hpp"
#include "render/bgfx/native_video_texture.hpp"
#include "render/bgfx/web_video_texture.hpp"

#include "assets/asset_preparation_io.hpp"
#include "noveltea/render/material_contract.hpp"
#include "noveltea/core/prepared_model_codec.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_world_mesh.hpp"

#include <bimg/bimg.h>
#include <bimg/decode.h>
#include <bx/allocator.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::bgfx_backend {
namespace {

[[nodiscard]] std::uint64_t saturating_add(std::uint64_t lhs, std::uint64_t rhs) noexcept
{
    return rhs > std::numeric_limits<std::uint64_t>::max() - lhs
               ? std::numeric_limits<std::uint64_t>::max()
               : lhs + rhs;
}

[[nodiscard]] std::uint64_t saturating_multiply(std::uint64_t value,
                                                std::uint64_t multiplier) noexcept
{
    if (value == 0 || multiplier == 0)
        return 0;
    return value > std::numeric_limits<std::uint64_t>::max() / multiplier
               ? std::numeric_limits<std::uint64_t>::max()
               : value * multiplier;
}

struct EncodedImageDimensions {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

[[nodiscard]] std::uint16_t big_u16(std::span<const std::uint8_t> bytes,
                                    std::size_t offset) noexcept
{
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[offset]) << 8u) |
                                      bytes[offset + 1u]);
}

[[nodiscard]] std::uint32_t big_u32(std::span<const std::uint8_t> bytes,
                                    std::size_t offset) noexcept
{
    return (static_cast<std::uint32_t>(bytes[offset]) << 24u) |
           (static_cast<std::uint32_t>(bytes[offset + 1u]) << 16u) |
           (static_cast<std::uint32_t>(bytes[offset + 2u]) << 8u) |
           static_cast<std::uint32_t>(bytes[offset + 3u]);
}

[[nodiscard]] std::uint16_t little_u16(std::span<const std::uint8_t> bytes,
                                       std::size_t offset) noexcept
{
    return static_cast<std::uint16_t>(bytes[offset]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1u]) << 8u);
}

[[nodiscard]] std::uint32_t little_u24(std::span<const std::uint8_t> bytes,
                                       std::size_t offset) noexcept
{
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1u]) << 8u) |
           (static_cast<std::uint32_t>(bytes[offset + 2u]) << 16u);
}

[[nodiscard]] std::uint32_t little_u32(std::span<const std::uint8_t> bytes,
                                       std::size_t offset) noexcept
{
    return little_u24(bytes, offset) | (static_cast<std::uint32_t>(bytes[offset + 3u]) << 24u);
}

[[nodiscard]] bool jpeg_sof_marker(std::uint8_t marker) noexcept
{
    switch (marker) {
    case 0xc0:
    case 0xc1:
    case 0xc2:
    case 0xc3:
    case 0xc5:
    case 0xc6:
    case 0xc7:
    case 0xc9:
    case 0xca:
    case 0xcb:
    case 0xcd:
    case 0xce:
    case 0xcf:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] std::optional<EncodedImageDimensions>
probe_encoded_image_dimensions(std::span<const std::uint8_t> bytes) noexcept
{
    constexpr std::array png_signature = {
        std::uint8_t{0x89}, std::uint8_t{'P'},  std::uint8_t{'N'},  std::uint8_t{'G'},
        std::uint8_t{0x0d}, std::uint8_t{0x0a}, std::uint8_t{0x1a}, std::uint8_t{0x0a}};
    if (bytes.size() >= 24u &&
        std::equal(png_signature.begin(), png_signature.end(), bytes.begin()) &&
        std::equal(bytes.begin() + 12, bytes.begin() + 16, "IHDR")) {
        return EncodedImageDimensions{.width = big_u32(bytes, 16), .height = big_u32(bytes, 20)};
    }

    if (bytes.size() >= 10u && bytes[0] == 'G' && bytes[1] == 'I' && bytes[2] == 'F') {
        return EncodedImageDimensions{.width = little_u16(bytes, 6),
                                      .height = little_u16(bytes, 8)};
    }

    if (bytes.size() >= 26u && bytes[0] == 'B' && bytes[1] == 'M') {
        const std::uint32_t width = little_u32(bytes, 18);
        const std::int32_t signed_height = static_cast<std::int32_t>(little_u32(bytes, 22));
        const std::uint32_t height = signed_height < 0
                                         ? static_cast<std::uint32_t>(-(signed_height + 1)) + 1u
                                         : static_cast<std::uint32_t>(signed_height);
        return EncodedImageDimensions{.width = width, .height = height};
    }

    if (bytes.size() >= 30u && std::equal(bytes.begin(), bytes.begin() + 4, "RIFF") &&
        std::equal(bytes.begin() + 8, bytes.begin() + 12, "WEBP")) {
        if (std::equal(bytes.begin() + 12, bytes.begin() + 16, "VP8X")) {
            return EncodedImageDimensions{.width = little_u24(bytes, 24) + 1u,
                                          .height = little_u24(bytes, 27) + 1u};
        }
        if (bytes.size() >= 25u && std::equal(bytes.begin() + 12, bytes.begin() + 16, "VP8L") &&
            bytes[20] == 0x2fu) {
            const std::uint32_t width = 1u + static_cast<std::uint32_t>(bytes[21]) +
                                        ((static_cast<std::uint32_t>(bytes[22]) & 0x3fu) << 8u);
            const std::uint32_t height = 1u + (static_cast<std::uint32_t>(bytes[22]) >> 6u) +
                                         (static_cast<std::uint32_t>(bytes[23]) << 2u) +
                                         ((static_cast<std::uint32_t>(bytes[24]) & 0x0fu) << 10u);
            return EncodedImageDimensions{.width = width, .height = height};
        }
        if (bytes.size() >= 30u && std::equal(bytes.begin() + 12, bytes.begin() + 16, "VP8 ") &&
            bytes[23] == 0x9du && bytes[24] == 0x01u && bytes[25] == 0x2au) {
            return EncodedImageDimensions{.width = little_u16(bytes, 26) & 0x3fffu,
                                          .height = little_u16(bytes, 28) & 0x3fffu};
        }
    }

    if (bytes.size() >= 4u && bytes[0] == 0xffu && bytes[1] == 0xd8u) {
        std::size_t offset = 2u;
        while (offset + 4u <= bytes.size()) {
            while (offset < bytes.size() && bytes[offset] == 0xffu)
                ++offset;
            if (offset >= bytes.size())
                break;
            const std::uint8_t marker = bytes[offset++];
            if (marker == 0xd8u || marker == 0xd9u || marker == 0x01u ||
                (marker >= 0xd0u && marker <= 0xd7u)) {
                continue;
            }
            if (offset + 2u > bytes.size())
                break;
            const std::uint16_t segment_size = big_u16(bytes, offset);
            if (segment_size < 2u || segment_size > bytes.size() - offset)
                break;
            if (jpeg_sof_marker(marker) && segment_size >= 7u) {
                return EncodedImageDimensions{.width = big_u16(bytes, offset + 5u),
                                              .height = big_u16(bytes, offset + 3u)};
            }
            offset += segment_size;
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::uint64_t rgba8_mip_chain_bytes(std::uint32_t width, std::uint32_t height,
                                                  bool mipmapped) noexcept
{
    std::uint64_t total = saturating_multiply(saturating_multiply(width, height), 4u);
    if (!mipmapped)
        return total;
    while (width > 1u || height > 1u) {
        width = std::max<std::uint32_t>(1u, width / 2u);
        height = std::max<std::uint32_t>(1u, height / 2u);
        total = saturating_add(total, saturating_multiply(saturating_multiply(width, height), 4u));
    }
    return total;
}

double srgb_to_linear(double value)
{
    return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

double srgb_byte_to_linear(std::uint8_t value)
{
    static const auto values = [] {
        std::array<double, 256> table{};
        for (std::size_t i = 0; i < table.size(); ++i)
            table[i] = srgb_to_linear(static_cast<double>(i) / 255);
        return table;
    }();
    return values[value];
}

std::uint8_t linear_to_srgb_byte(double value)
{
    // Round in encoded sRGB space; precompute the corresponding linear thresholds.
    static const auto thresholds = [] {
        std::array<double, 255> table{};
        for (std::size_t i = 0; i < table.size(); ++i)
            table[i] = srgb_to_linear((static_cast<double>(i) + 0.5) / 255);
        return table;
    }();
    return static_cast<std::uint8_t>(std::upper_bound(thresholds.begin(), thresholds.end(), value) -
                                     thresholds.begin());
}

template<bool Srgb>
[[nodiscard]] std::vector<std::uint8_t> build_next_rgba8_mip(std::span<const std::uint8_t> previous,
                                                             std::uint16_t previous_width,
                                                             std::uint16_t previous_height)
{
    const std::uint16_t next_width = std::max<std::uint16_t>(1, previous_width / 2);
    const std::uint16_t next_height = std::max<std::uint16_t>(1, previous_height / 2);
    std::vector<std::uint8_t> next(static_cast<std::size_t>(next_width) * next_height * 4u);
    for (std::uint16_t y = 0; y < next_height; ++y) {
        const std::uint16_t source_y_begin = static_cast<std::uint16_t>(
            static_cast<std::uint32_t>(y) * previous_height / next_height);
        const std::uint16_t source_y_end = static_cast<std::uint16_t>(
            static_cast<std::uint32_t>(y + 1) * previous_height / next_height);
        for (std::uint16_t x = 0; x < next_width; ++x) {
            const std::uint16_t source_x_begin = static_cast<std::uint16_t>(
                static_cast<std::uint32_t>(x) * previous_width / next_width);
            const std::uint16_t source_x_end = static_cast<std::uint16_t>(
                static_cast<std::uint32_t>(x + 1) * previous_width / next_width);
            for (std::size_t channel = 0; channel < 4; ++channel) {
                std::uint32_t sum = 0;
                double linear_sum = 0;
                std::uint32_t samples = 0;
                for (std::uint16_t sample_y = source_y_begin; sample_y < source_y_end; ++sample_y) {
                    for (std::uint16_t sample_x = source_x_begin; sample_x < source_x_end;
                         ++sample_x) {
                        const std::size_t source_index =
                            (static_cast<std::size_t>(sample_y) * previous_width + sample_x) * 4u +
                            channel;
                        sum += previous[source_index];
                        if constexpr (Srgb)
                            if (channel < 3)
                                linear_sum += srgb_byte_to_linear(previous[source_index]);
                        ++samples;
                    }
                }
                const std::size_t destination_index =
                    (static_cast<std::size_t>(y) * next_width + x) * 4u + channel;
                if constexpr (Srgb) {
                    if (channel < 3) {
                        next[destination_index] = linear_to_srgb_byte(linear_sum / samples);
                        continue;
                    }
                }
                next[destination_index] = static_cast<std::uint8_t>((sum + samples / 2u) / samples);
            }
        }
    }
    return next;
}

[[nodiscard]] std::vector<std::uint8_t> build_next_rgba8_mip(std::span<const std::uint8_t> previous,
                                                             std::uint16_t previous_width,
                                                             std::uint16_t previous_height,
                                                             assets::TextureColorSpace color_space)
{
    return color_space == assets::TextureColorSpace::Srgb
               ? build_next_rgba8_mip<true>(previous, previous_width, previous_height)
               : build_next_rgba8_mip<false>(previous, previous_width, previous_height);
}

[[nodiscard]] std::uint64_t material_prepared_size(const MaterialDefinition& material) noexcept
{
    std::uint64_t total = sizeof(MaterialDefinition);
    total = saturating_add(total, material.id.string().size());
    total = saturating_add(total, material.shader.string().size());
    total = saturating_add(total, material.display_name.size());
    total = saturating_add(
        total, saturating_multiply(material.uniforms.size(), sizeof(MaterialUniformAssignment)));
    for (const auto& uniform : material.uniforms)
        total = saturating_add(total, uniform.name.size());
    total = saturating_add(
        total, saturating_multiply(material.textures.size(), sizeof(MaterialTextureAssignment)));
    for (const auto& texture : material.textures) {
        total = saturating_add(total, texture.sampler.size());
        total = saturating_add(total, texture.source.size());
    }
    return total;
}

template<class T>
[[nodiscard]] core::Result<assets::PreparedAsset<T>, core::Diagnostics>
preparation_failure(std::string code, std::string message)
{
    return core::Result<assets::PreparedAsset<T>, core::Diagnostics>::failure(
        {{.code = std::move(code), .message = std::move(message)}});
}

[[nodiscard]] assets::TextureAlphaCoverage
build_alpha_coverage(std::span<const std::uint8_t> rgba8, std::uint16_t width, std::uint16_t height)
{
    assets::TextureAlphaCoverage coverage;
    coverage.width = width;
    coverage.height = height;
    coverage.spatial_index = assets::RasterCoverageIndex::build(
        width, height,
        [&](auto x, auto y) { return rgba8[(std::size_t{y} * width + x) * 4u + 3u]; },
        [](auto, auto) { return std::uint8_t{0}; }, false);
    const auto pixel_count = static_cast<std::size_t>(width) * height;
    for (std::size_t index = 0; index < pixel_count; ++index) {
        const auto alpha = rgba8[index * 4u + 3u];
        if (alpha == 0 || alpha == 255)
            continue;
        coverage.alpha_samples.resize(pixel_count);
        for (std::size_t pixel = 0; pixel < pixel_count; ++pixel)
            coverage.alpha_samples[pixel] = rgba8[pixel * 4u + 3u];
        return coverage;
    }
    coverage.row_stride_bytes = (static_cast<std::uint32_t>(width) + 7u) / 8u;
    coverage.occupancy_bits.assign(static_cast<std::size_t>(coverage.row_stride_bytes) * height,
                                   0u);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            if (rgba8[(static_cast<std::size_t>(y) * width + x) * 4u + 3u] == 0u)
                continue;
            coverage
                .occupancy_bits[static_cast<std::size_t>(y) * coverage.row_stride_bytes + x / 8u] |=
                static_cast<std::uint8_t>(1u << (x & 7u));
        }
    }
    return coverage;
}

} // namespace

bool texture_sampler_uses_linear_filtering(MaterialTextureSampler sampler) noexcept
{
    return sampler == MaterialTextureSampler::ClampLinear ||
           sampler == MaterialTextureSampler::RepeatLinear;
}

std::uint64_t model_texture_sampler_flags(const assets::ModelTextureSampling& sampling) noexcept
{
    std::uint64_t flags = 0;
    if (sampling.wrap_u == core::ModelWrap::ClampToEdge)
        flags |= BGFX_SAMPLER_U_CLAMP;
    else if (sampling.wrap_u == core::ModelWrap::MirroredRepeat)
        flags |= BGFX_SAMPLER_U_MIRROR;
    if (sampling.wrap_v == core::ModelWrap::ClampToEdge)
        flags |= BGFX_SAMPLER_V_CLAMP;
    else if (sampling.wrap_v == core::ModelWrap::MirroredRepeat)
        flags |= BGFX_SAMPLER_V_MIRROR;
    if (sampling.min_filter == core::ModelFilter::Nearest)
        flags |= BGFX_SAMPLER_MIN_POINT;
    if (sampling.mag_filter == core::ModelFilter::Nearest)
        flags |= BGFX_SAMPLER_MAG_POINT;
    if (sampling.mip_filter != core::ModelMipFilter::Linear)
        flags |= BGFX_SAMPLER_MIP_POINT;
    return flags;
}

namespace {
bool texture_request_uses_mips(const assets::TextureAssetRequest& request) noexcept
{
    return request.model_sampling ? request.model_sampling->mip_filter != core::ModelMipFilter::None
                                  : texture_sampler_uses_linear_filtering(request.sampler);
}

assets::TextureColorSpace texture_request_color_space(const assets::TextureAssetRequest& request)
{
    return request.model_sampling ? request.model_sampling->color_space
                                  : assets::TextureColorSpace::Linear;
}
} // namespace

Rgba8MipChain build_rgba8_mip_chain(std::span<const std::uint8_t> base_level, std::uint16_t width,
                                    std::uint16_t height, assets::TextureColorSpace color_space)
{
    Rgba8MipChain result;
    const std::size_t base_size = static_cast<std::size_t>(width) * height * 4u;
    if (width == 0 || height == 0 || base_level.size() != base_size)
        return result;

    result.bytes.assign(base_level.begin(), base_level.end());
    result.mip_count = 1;
    std::vector<std::uint8_t> previous(base_level.begin(), base_level.end());
    std::uint16_t previous_width = width;
    std::uint16_t previous_height = height;
    while (previous_width > 1 || previous_height > 1) {
        const std::uint16_t next_width = std::max<std::uint16_t>(1, previous_width / 2);
        const std::uint16_t next_height = std::max<std::uint16_t>(1, previous_height / 2);
        auto next = build_next_rgba8_mip(previous, previous_width, previous_height, color_space);
        result.bytes.insert(result.bytes.end(), next.begin(), next.end());
        previous = std::move(next);
        previous_width = next_width;
        previous_height = next_height;
        ++result.mip_count;
    }
    return result;
}

struct TexturePreparationTask::Impl {
    static constexpr std::uint8_t AlphaCoverageCapability = 1u << 0u;
    static constexpr std::uint8_t CapabilitiesFrozen = 1u << 7u;

    enum class Stage : std::uint8_t {
        Reading,
        Sizing,
        AwaitingReservation,
        Decoding,
        Mipmaps,
        Ready,
    };

    Impl(const assets::AssetManager& configured_assets, TexturePreparationOwner& configured_owner,
         assets::TextureAssetRequest configured_request)
        : assets(configured_assets), owner(configured_owner), request(std::move(configured_request))
    {
        if (request.retain_alpha_coverage)
            capability_state.store(AlphaCoverageCapability, std::memory_order_relaxed);
        if (request.path.empty()) {
            stage = Stage::Ready;
            return;
        }
        const std::uint64_t source_size =
            assets::detail::estimated_source_size(assets, request.path);
        const std::uint64_t estimated_pixels = saturating_multiply(source_size, 4);
        estimate.gpu_bytes = estimated_pixels;
        estimate.temporary_bytes =
            saturating_add(source_size, saturating_multiply(estimated_pixels, 2));
        read = std::make_unique<assets::detail::IncrementalAssetRead>(assets, request.path,
                                                                      "assets.texture_preparation");
    }

    const assets::AssetManager& assets;
    TexturePreparationOwner& owner;
    assets::TextureAssetRequest request;
    std::unique_ptr<assets::detail::IncrementalAssetRead> read;
    assets::AssetBytes source_bytes;
    std::vector<std::uint8_t> current_mip;
    PreparedTextureUpload prepared;
    assets::ResidencyCost estimate;
    Stage stage = Stage::Reading;
    std::uint16_t current_width = 0;
    std::uint16_t current_height = 0;
    std::uint64_t compressed_bytes = 0;
    std::uint64_t uncompressed_bytes = 0;
    bool finalized = false;
    bool awaiting_reservation_update = false;
    bool alpha_coverage_prepared = false;
    std::atomic<std::uint8_t> capability_state{0};

    [[nodiscard]] assets::AssetPreparationCapabilities requested_capabilities() const noexcept
    {
        return {.retain_alpha_coverage = request.retain_alpha_coverage};
    }

    [[nodiscard]] bool
    request_additional_capabilities(assets::AssetPreparationCapabilities capabilities) noexcept
    {
        if (!capabilities.retain_alpha_coverage)
            return true;
        auto current = capability_state.load(std::memory_order_acquire);
        while (true) {
            if ((current & AlphaCoverageCapability) != 0u)
                return true;
            if ((current & CapabilitiesFrozen) != 0u)
                return false;
            if (capability_state.compare_exchange_weak(
                    current, static_cast<std::uint8_t>(current | AlphaCoverageCapability),
                    std::memory_order_acq_rel, std::memory_order_acquire)) {
                return true;
            }
        }
    }

    [[nodiscard]] assets::AssetPreparationCapabilities freeze_capabilities() noexcept
    {
        auto current = capability_state.load(std::memory_order_acquire);
        while ((current & CapabilitiesFrozen) == 0u) {
            if (capability_state.compare_exchange_weak(
                    current, static_cast<std::uint8_t>(current | CapabilitiesFrozen),
                    std::memory_order_acq_rel, std::memory_order_acquire)) {
                current = static_cast<std::uint8_t>(current | CapabilitiesFrozen);
                break;
            }
        }
        return {.retain_alpha_coverage = (current & AlphaCoverageCapability) != 0u};
    }
};

class TextureAlphaCoverageEnrichmentTask final
    : public assets::AssetEnrichmentTask<assets::TextureAsset> {
public:
    TextureAlphaCoverageEnrichmentTask(const assets::AssetManager& assets,
                                       assets::TextureAssetRequest request)
        : m_assets(assets), m_request(std::move(request))
    {
        m_request.retain_alpha_coverage = true;
        const std::uint64_t source_size =
            assets::detail::estimated_source_size(m_assets, m_request.path);
        const std::uint64_t estimated_pixels = saturating_multiply(source_size, 4u);
        m_estimate.temporary_bytes =
            saturating_add(source_size, saturating_multiply(estimated_pixels, 2u));
        m_read = std::make_unique<assets::detail::IncrementalAssetRead>(
            m_assets, m_request.path, "assets.texture_alpha_enrichment");
    }

    [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override
    {
        return m_estimate;
    }

    [[nodiscard]] bool reservation_update_required_on_owner() const noexcept override
    {
        return m_awaiting_reservation_update;
    }

    void reservation_update_granted_on_owner() noexcept override
    {
        if (!m_awaiting_reservation_update)
            return;
        m_awaiting_reservation_update = false;
        m_stage = Stage::Decoding;
    }

    [[nodiscard]] assets::AssetCacheState cache_state_for_next_step() const noexcept override
    {
        return m_stage == Stage::Reading ? assets::AssetCacheState::Reading
                                         : assets::AssetCacheState::Preparing;
    }

    [[nodiscard]] assets::AssetPreparationTelemetry telemetry_on_owner() const noexcept override
    {
        return {.compressed_bytes = m_compressed_bytes, .uncompressed_bytes = m_uncompressed_bytes};
    }

    [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override
    {
        if (context.cancellation_requested())
            return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};

        switch (m_stage) {
        case Stage::Reading: {
            auto outcome = m_read->step(context);
            if (outcome.status == jobs::JobStepStatus::Failed)
                return outcome;
            if (!m_read->ready())
                return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
            m_compressed_bytes = m_read->compressed_bytes();
            m_uncompressed_bytes = m_read->uncompressed_bytes();
            m_source_bytes = m_read->take_bytes();
            m_read.reset();
            m_stage = Stage::Sizing;
            return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
        }
        case Stage::Sizing: {
            const auto dimensions = probe_encoded_image_dimensions(m_source_bytes);
            if (!dimensions || dimensions->width == 0 || dimensions->height == 0 ||
                dimensions->width > UINT16_MAX || dimensions->height > UINT16_MAX) {
                return {.status = jobs::JobStepStatus::Failed,
                        .diagnostics = {{.code = "assets.texture_enrichment.invalid_dimensions",
                                         .message = "texture dimensions are unavailable or "
                                                    "unsupported '" +
                                                    m_request.path + "'"}}};
            }
            const std::uint64_t base_bytes =
                saturating_multiply(saturating_multiply(dimensions->width, dimensions->height), 4u);
            const std::uint64_t alpha_bytes =
                saturating_add(saturating_multiply(dimensions->width, dimensions->height),
                               assets::RasterCoverageIndex::estimate_bytes(
                                   dimensions->width, dimensions->height, false));
            std::uint64_t peak = m_source_bytes.size();
            peak = saturating_add(peak, saturating_multiply(base_bytes, 2u));
            peak = saturating_add(peak, alpha_bytes);
            if (peak == std::numeric_limits<std::uint64_t>::max()) {
                return {.status = jobs::JobStepStatus::Failed,
                        .diagnostics = {{.code = "assets.texture_enrichment.size_overflow",
                                         .message = "texture alpha enrichment exceeds supported "
                                                    "limits '" +
                                                    m_request.path + "'"}}};
            }
            m_estimate.prepared_cpu_bytes = alpha_bytes;
            m_estimate.temporary_bytes = peak;
            m_awaiting_reservation_update = true;
            m_stage = Stage::AwaitingReservation;
            return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
        }
        case Stage::AwaitingReservation:
            return {.status = jobs::JobStepStatus::Failed,
                    .diagnostics = {
                        {.code = "assets.texture_enrichment.reservation_not_updated",
                         .message = "texture alpha enrichment resumed before memory reservation "
                                    "update"}}};
        case Stage::Decoding: {
            if (m_source_bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
                return {.status = jobs::JobStepStatus::Failed,
                        .diagnostics = {{.code = "assets.texture_enrichment.source_too_large",
                                         .message = "texture source exceeds bimg decode limits '" +
                                                    m_request.path + "'"}}};
            }
            bx::DefaultAllocator allocator;
            bimg::ImageContainer* image = bimg::imageParse(
                &allocator, m_source_bytes.data(), static_cast<uint32_t>(m_source_bytes.size()),
                bimg::TextureFormat::RGBA8);
            if (!image) {
                return {.status = jobs::JobStepStatus::Failed,
                        .diagnostics = {
                            {.code = "assets.texture_enrichment.decode_failed",
                             .message = "bimg could not decode texture '" + m_request.path + "'"}}};
            }
            bimg::ImageMip base_mip;
            const bool valid_base =
                image->m_width > 0 && image->m_height > 0 && image->m_width <= UINT16_MAX &&
                image->m_height <= UINT16_MAX && image->m_numLayers == 1 &&
                bimg::imageGetNumSlices(*image) == 1 &&
                bimg::imageGetRawData(*image, 0, 0, image->m_data, image->m_size, base_mip) &&
                base_mip.m_format == bimg::TextureFormat::RGBA8;
            if (!valid_base) {
                bimg::imageFree(image);
                return {.status = jobs::JobStepStatus::Failed,
                        .diagnostics = {{.code = "assets.texture_enrichment.unsupported_image",
                                         .message = "decoded texture is not a supported RGBA8 2D "
                                                    "image '" +
                                                    m_request.path + "'"}}};
            }
            const auto base_bytes = std::span<const std::uint8_t>(
                base_mip.m_data,
                static_cast<std::size_t>(base_mip.m_width) * base_mip.m_height * 4u);
            auto coverage =
                build_alpha_coverage(base_bytes, static_cast<std::uint16_t>(base_mip.m_width),
                                     static_cast<std::uint16_t>(base_mip.m_height));
            bimg::imageFree(image);
            m_source_bytes.clear();
            m_source_bytes.shrink_to_fit();
            m_coverage = std::move(coverage);
            m_stage = Stage::Ready;
            return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
        }
        case Stage::Ready:
            return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
        }
        return {.status = jobs::JobStepStatus::Failed,
                .diagnostics = {{.code = "assets.texture_enrichment.invalid_state",
                                 .message = "texture alpha enrichment entered an invalid state"}}};
    }

    [[nodiscard]] core::Result<assets::PreparedAssetEnrichment<assets::TextureAsset>,
                               core::Diagnostics>
    finalize_on_owner() noexcept override
    {
        if (m_stage != Stage::Ready || m_finalized || !m_coverage) {
            return core::Result<assets::PreparedAssetEnrichment<assets::TextureAsset>,
                                core::Diagnostics>::
                failure(
                    {{.code = "assets.texture_enrichment.not_ready",
                      .message = "texture alpha enrichment was finalized before it was ready"}});
        }
        m_finalized = true;
        const std::uint64_t alpha_bytes = m_coverage->retained_bytes();
        auto coverage = std::make_shared<assets::TextureAlphaCoverage>(std::move(*m_coverage));
        return core::Result<assets::PreparedAssetEnrichment<assets::TextureAsset>,
                            core::Diagnostics>::success({.additional_cost = {.prepared_cpu_bytes =
                                                                                 alpha_bytes},
                                                         .capabilities = {.retain_alpha_coverage =
                                                                              true},
                                                         .apply_on_owner =
                                                             [coverage = std::move(coverage)](
                                                                 assets::TextureAsset& asset) {
                                                                 asset.alpha_coverage =
                                                                     std::move(*coverage);
                                                             }});
    }

private:
    enum class Stage : std::uint8_t {
        Reading,
        Sizing,
        AwaitingReservation,
        Decoding,
        Ready,
    };

    const assets::AssetManager& m_assets;
    assets::TextureAssetRequest m_request;
    std::unique_ptr<assets::detail::IncrementalAssetRead> m_read;
    assets::AssetBytes m_source_bytes;
    std::optional<assets::TextureAlphaCoverage> m_coverage;
    assets::ResidencyCost m_estimate;
    Stage m_stage = Stage::Reading;
    std::uint64_t m_compressed_bytes = 0;
    std::uint64_t m_uncompressed_bytes = 0;
    bool m_finalized = false;
    bool m_awaiting_reservation_update = false;
};

TexturePreparationTask::TexturePreparationTask(const assets::AssetManager& assets,
                                               TexturePreparationOwner& owner,
                                               assets::TextureAssetRequest request)
    : m_impl(std::make_unique<Impl>(assets, owner, std::move(request)))
{
}

TexturePreparationTask::~TexturePreparationTask() = default;

assets::AssetPreparationCapabilities
TexturePreparationTask::requested_capabilities_on_owner() const noexcept
{
    return m_impl->requested_capabilities();
}

bool TexturePreparationTask::requires_strict_residency_on_owner() const noexcept
{
    return m_impl->request.model_sampling.has_value();
}

bool TexturePreparationTask::request_additional_capabilities(
    assets::AssetPreparationCapabilities capabilities) noexcept
{
    return m_impl->request_additional_capabilities(capabilities);
}

assets::AssetPreparationCapabilities
TexturePreparationTask::provided_capabilities_on_owner() const noexcept
{
    return {.retain_alpha_coverage = m_impl->finalized && m_impl->alpha_coverage_prepared};
}

std::unique_ptr<assets::AssetEnrichmentTask<assets::TextureAsset>>
TexturePreparationTask::create_enrichment_task_on_owner(
    assets::AssetPreparationCapabilities capabilities) const
{
    if (!capabilities.retain_alpha_coverage || m_impl->request.path.empty())
        return {};
    return std::make_unique<TextureAlphaCoverageEnrichmentTask>(m_impl->assets, m_impl->request);
}

assets::ResidencyCost TexturePreparationTask::estimated_cost_on_owner() const noexcept
{
    return m_impl->estimate;
}

bool TexturePreparationTask::reservation_update_required_on_owner() const noexcept
{
    return m_impl->awaiting_reservation_update;
}

void TexturePreparationTask::reservation_update_granted_on_owner() noexcept
{
    if (!m_impl->awaiting_reservation_update)
        return;
    m_impl->awaiting_reservation_update = false;
    m_impl->stage = Impl::Stage::Decoding;
}

assets::AssetCacheState TexturePreparationTask::cache_state_for_next_step() const noexcept
{
    return m_impl->stage == Impl::Stage::Reading ? assets::AssetCacheState::Reading
                                                 : assets::AssetCacheState::Preparing;
}

assets::AssetPreparationTelemetry TexturePreparationTask::telemetry_on_owner() const noexcept
{
    return {.compressed_bytes = m_impl->compressed_bytes,
            .uncompressed_bytes = m_impl->uncompressed_bytes};
}

jobs::JobStepOutcome TexturePreparationTask::step(jobs::JobContext& context) noexcept
{
    if (context.cancellation_requested())
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};

    switch (m_impl->stage) {
    case Impl::Stage::Reading: {
        auto outcome = m_impl->read->step(context);
        if (outcome.status == jobs::JobStepStatus::Failed)
            return outcome;
        if (!m_impl->read->ready())
            return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
        m_impl->compressed_bytes = m_impl->read->compressed_bytes();
        m_impl->uncompressed_bytes = m_impl->read->uncompressed_bytes();
        m_impl->source_bytes = m_impl->read->take_bytes();
        m_impl->read.reset();
        m_impl->stage = Impl::Stage::Sizing;
        return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
    }
    case Impl::Stage::Sizing: {
        const auto capabilities = m_impl->freeze_capabilities();
        m_impl->request.retain_alpha_coverage = capabilities.retain_alpha_coverage;
        const auto dimensions = probe_encoded_image_dimensions(m_impl->source_bytes);
        if (!dimensions || dimensions->width == 0 || dimensions->height == 0 ||
            dimensions->width > UINT16_MAX || dimensions->height > UINT16_MAX) {
            return {
                .status = jobs::JobStepStatus::Failed,
                .diagnostics = {{.code = "assets.texture_preparation.invalid_dimensions",
                                 .message = "texture dimensions are unavailable or unsupported '" +
                                            m_impl->request.path + "'"}}};
        }
        const bool mipmapped = !m_impl->request.region_highlight &&
                               texture_request_uses_mips(m_impl->request) &&
                               (dimensions->width > 1u || dimensions->height > 1u);
        const std::uint64_t base_bytes =
            saturating_multiply(saturating_multiply(dimensions->width, dimensions->height), 4u);
        const std::uint64_t mip_bytes =
            m_impl->request.region_highlight
                ? base_bytes / 4u
                : rgba8_mip_chain_bytes(dimensions->width, dimensions->height, mipmapped);
        const std::uint64_t next_mip_bytes =
            mipmapped
                ? saturating_multiply(
                      saturating_multiply(std::max<std::uint32_t>(1u, dimensions->width / 2u),
                                          std::max<std::uint32_t>(1u, dimensions->height / 2u)),
                      4u)
                : 0u;
        const std::uint64_t alpha_bytes =
            m_impl->request.retain_alpha_coverage
                ? saturating_add(saturating_multiply(dimensions->width, dimensions->height),
                                 assets::RasterCoverageIndex::estimate_bytes(
                                     dimensions->width, dimensions->height, false))
                : 0u;
        const auto mask_bytes =
            m_impl->request.retain_region_mask_coverage
                ? saturating_add(saturating_add(saturating_multiply(base_bytes / 4u, 3u), 256u),
                                 assets::RasterCoverageIndex::estimate_bytes(
                                     dimensions->width, dimensions->height, true))
                : 0u;
        std::uint64_t peak = m_impl->source_bytes.size();
        peak = saturating_add(peak, saturating_multiply(base_bytes, 2u));
        peak = saturating_add(peak, saturating_multiply(mip_bytes, 2u));
        peak = saturating_add(peak, next_mip_bytes);
        peak = saturating_add(peak, alpha_bytes);
        peak = saturating_add(peak, mask_bytes);
        // The binary raster conversion temporarily decodes explicit coverage.
        if (m_impl->request.region_highlight)
            peak = saturating_add(peak, base_bytes);
        if (peak == std::numeric_limits<std::uint64_t>::max() ||
            mip_bytes > std::numeric_limits<std::size_t>::max()) {
            return {.status = jobs::JobStepStatus::Failed,
                    .diagnostics = {{.code = "assets.texture_preparation.size_overflow",
                                     .message = "texture decoded size exceeds supported limits '" +
                                                m_impl->request.path + "'"}}};
        }
        m_impl->estimate.gpu_bytes = mip_bytes;
        m_impl->estimate.prepared_cpu_bytes = saturating_add(alpha_bytes, mask_bytes);
        m_impl->estimate.temporary_bytes = peak;
        m_impl->awaiting_reservation_update = true;
        m_impl->stage = Impl::Stage::AwaitingReservation;
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    }
    case Impl::Stage::AwaitingReservation:
        return {.status = jobs::JobStepStatus::Failed,
                .diagnostics = {
                    {.code = "assets.texture_preparation.reservation_not_updated",
                     .message = "texture decoding resumed before memory reservation update"}}};
    case Impl::Stage::Decoding: {
        if (m_impl->source_bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
            return {.status = jobs::JobStepStatus::Failed,
                    .diagnostics = {{.code = "assets.texture_preparation.source_too_large",
                                     .message = "texture source exceeds bimg decode limits '" +
                                                m_impl->request.path + "'"}}};
        }
        bx::DefaultAllocator allocator;
        bimg::ImageContainer* image = bimg::imageParse(
            &allocator, m_impl->source_bytes.data(),
            static_cast<uint32_t>(m_impl->source_bytes.size()), bimg::TextureFormat::RGBA8);
        if (!image) {
            return {.status = jobs::JobStepStatus::Failed,
                    .diagnostics = {{.code = "assets.texture_preparation.decode_failed",
                                     .message = "bimg could not decode texture '" +
                                                m_impl->request.path + "'"}}};
        }

        bimg::ImageMip base_mip;
        const bool valid_base =
            image->m_width > 0 && image->m_height > 0 && image->m_width <= UINT16_MAX &&
            image->m_height <= UINT16_MAX && image->m_numLayers == 1 &&
            bimg::imageGetNumSlices(*image) == 1 &&
            bimg::imageGetRawData(*image, 0, 0, image->m_data, image->m_size, base_mip) &&
            base_mip.m_format == bimg::TextureFormat::RGBA8;
        if (!valid_base) {
            bimg::imageFree(image);
            return {
                .status = jobs::JobStepStatus::Failed,
                .diagnostics = {{.code = "assets.texture_preparation.unsupported_image",
                                 .message = "decoded texture is not a supported RGBA8 2D image '" +
                                            m_impl->request.path + "'"}}};
        }

        const auto base_bytes = std::span<const std::uint8_t>(
            base_mip.m_data, static_cast<std::size_t>(base_mip.m_width) * base_mip.m_height * 4u);
        m_impl->prepared.request = m_impl->request;
        m_impl->prepared.width = static_cast<std::uint16_t>(base_mip.m_width);
        m_impl->prepared.height = static_cast<std::uint16_t>(base_mip.m_height);
        m_impl->prepared.mip_count = 1;
        if (m_impl->request.region_highlight) {
            m_impl->prepared.bytes = assets::decode_region_highlight_bytes(
                base_bytes, m_impl->prepared.width, m_impl->prepared.height,
                *m_impl->request.region_highlight);
            bimg::imageFree(image);
            if (m_impl->prepared.bytes.empty())
                return {
                    .status = jobs::JobStepStatus::Failed,
                    .diagnostics = {{.code = "assets.region_highlight.invalid_mask",
                                     .message = "Input Region highlight mask or key is invalid"}}};
            m_impl->source_bytes.clear();
            m_impl->source_bytes.shrink_to_fit();
            m_impl->stage = Impl::Stage::Ready;
            return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
        }
        m_impl->prepared.bytes.assign(base_bytes.begin(), base_bytes.end());
        if (m_impl->request.retain_alpha_coverage) {
            m_impl->prepared.alpha_coverage =
                build_alpha_coverage(base_bytes, static_cast<std::uint16_t>(base_mip.m_width),
                                     static_cast<std::uint16_t>(base_mip.m_height));
            m_impl->alpha_coverage_prepared = true;
        }
        if (m_impl->request.retain_region_mask_coverage) {
            auto coverage = assets::decode_region_mask_coverage(base_bytes, m_impl->prepared.width,
                                                                m_impl->prepared.height);
            if (!coverage) {
                bimg::imageFree(image);
                return {.status = jobs::JobStepStatus::Failed,
                        .diagnostics = {{.code = "assets.region_mask.decode_failed",
                                         .message = "Invalid Input Region mask image"}}};
            }
            m_impl->prepared.region_mask_coverage =
                std::make_shared<const assets::RegionMaskCoverage>(std::move(*coverage));
        }
        m_impl->current_mip.assign(base_bytes.begin(), base_bytes.end());
        m_impl->current_width = m_impl->prepared.width;
        m_impl->current_height = m_impl->prepared.height;
        bimg::imageFree(image);
        m_impl->source_bytes.clear();
        m_impl->source_bytes.shrink_to_fit();

        if (texture_request_uses_mips(m_impl->request) &&
            (m_impl->current_width > 1 || m_impl->current_height > 1)) {
            m_impl->stage = Impl::Stage::Mipmaps;
            return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
        }
        m_impl->stage = Impl::Stage::Ready;
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    }
    case Impl::Stage::Mipmaps: {
        auto next =
            build_next_rgba8_mip(m_impl->current_mip, m_impl->current_width, m_impl->current_height,
                                 texture_request_color_space(m_impl->request));
        m_impl->prepared.bytes.insert(m_impl->prepared.bytes.end(), next.begin(), next.end());
        m_impl->current_mip = std::move(next);
        m_impl->current_width = std::max<std::uint16_t>(1, m_impl->current_width / 2);
        m_impl->current_height = std::max<std::uint16_t>(1, m_impl->current_height / 2);
        ++m_impl->prepared.mip_count;
        if (m_impl->current_width == 1 && m_impl->current_height == 1) {
            m_impl->current_mip.clear();
            m_impl->stage = Impl::Stage::Ready;
            return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
        }
        return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
    }
    case Impl::Stage::Ready:
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    }
    return {.status = jobs::JobStepStatus::Failed,
            .diagnostics = {{.code = "assets.texture_preparation.invalid_state",
                             .message = "texture preparation entered an invalid state"}}};
}

core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>
TexturePreparationTask::finalize_on_owner() noexcept
{
    if (m_impl->stage != Impl::Stage::Ready || m_impl->finalized) {
        return preparation_failure<assets::TextureAsset>(
            "assets.texture_preparation.not_ready",
            "texture preparation was finalized before it was ready");
    }
    m_impl->finalized = true;
    if (m_impl->request.path.empty())
        m_impl->prepared.request = m_impl->request;
    return m_impl->owner.finalize_texture_on_owner(std::move(m_impl->prepared));
}

struct HotspotMaskPreparationTask::Impl {
    Impl(HotspotMaskPreparationOwner& configured_owner,
         assets::HotspotMaskAssetRequest configured_request)
        : owner(configured_owner), request(std::move(configured_request)), prepared{request, {}}
    {
        const auto byte_count = static_cast<std::uint64_t>(request.width) * request.height;
        estimate.gpu_bytes = byte_count;
        estimate.temporary_bytes = byte_count;
    }

    HotspotMaskPreparationOwner& owner;
    assets::HotspotMaskAssetRequest request;
    PreparedHotspotMaskUpload prepared;
    assets::ResidencyCost estimate;
    std::uint32_t next_row = 0;
    bool allocated = false;
    bool finalized = false;
};

HotspotMaskPreparationTask::HotspotMaskPreparationTask(HotspotMaskPreparationOwner& owner,
                                                       assets::HotspotMaskAssetRequest request)
    : m_impl(std::make_unique<Impl>(owner, std::move(request)))
{
}

HotspotMaskPreparationTask::~HotspotMaskPreparationTask() = default;

assets::ResidencyCost HotspotMaskPreparationTask::estimated_cost_on_owner() const noexcept
{
    return m_impl->estimate;
}

assets::AssetPreparationTelemetry HotspotMaskPreparationTask::telemetry_on_owner() const noexcept
{
    return {.uncompressed_bytes =
                static_cast<std::uint64_t>(m_impl->request.width) * m_impl->request.height};
}

jobs::JobStepOutcome HotspotMaskPreparationTask::step(jobs::JobContext& context) noexcept
{
    if (context.cancellation_requested()) {
        m_impl->prepared.bytes.clear();
        m_impl->prepared.bytes.shrink_to_fit();
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    }
    if (m_impl->request.width == 0 || m_impl->request.height == 0 ||
        m_impl->request.regions.empty()) {
        return {
            .status = jobs::JobStepStatus::Failed,
            .diagnostics = {{.code = "assets.hotspot_mask.invalid_request",
                             .message = "hotspot mask requires nonzero dimensions and regions"}}};
    }
    if (!m_impl->allocated) {
        const auto byte_count =
            static_cast<std::size_t>(m_impl->request.width) * m_impl->request.height;
        m_impl->prepared.bytes.assign(byte_count, 0u);
        m_impl->allocated = true;
    }
    const std::uint32_t rows_by_bytes =
        std::max<std::uint32_t>(1u, (256u * 1024u) / m_impl->request.width);
    const std::uint32_t rows_this_step = std::min<std::uint32_t>(64u, rows_by_bytes);
    const std::uint32_t end_row =
        std::min<std::uint32_t>(m_impl->request.height, m_impl->next_row + rows_this_step);
    for (std::uint32_t y = m_impl->next_row; y < end_row; ++y) {
        const double v = (static_cast<double>(y) + 0.5) / m_impl->request.height;
        for (std::uint32_t x = 0; x < m_impl->request.width; ++x) {
            const double u = (static_cast<double>(x) + 0.5) / m_impl->request.width;
            const bool covered =
                std::any_of(m_impl->request.regions.begin(), m_impl->request.regions.end(),
                            [u, v](const assets::HotspotMaskRegionInput& region) {
                                const auto& bounds = region.bounds;
                                return u >= bounds.x && v >= bounds.y &&
                                       u < bounds.x + bounds.width && v < bounds.y + bounds.height;
                            });
            if (covered) {
                m_impl->prepared.bytes[static_cast<std::size_t>(y) * m_impl->request.width + x] =
                    255u;
            }
        }
    }
    m_impl->next_row = end_row;
    return {.status = end_row == m_impl->request.height ? jobs::JobStepStatus::Completed
                                                        : jobs::JobStepStatus::Yielded,
            .diagnostics = {}};
}

core::Result<assets::PreparedAsset<assets::HotspotMaskAsset>, core::Diagnostics>
HotspotMaskPreparationTask::finalize_on_owner() noexcept
{
    if (m_impl->next_row != m_impl->request.height || m_impl->finalized) {
        return preparation_failure<assets::HotspotMaskAsset>(
            "assets.hotspot_mask.not_ready",
            "hotspot mask preparation was finalized before it was ready");
    }
    m_impl->finalized = true;
    return m_impl->owner.finalize_hotspot_mask_on_owner(std::move(m_impl->prepared));
}

struct ShaderMaterialPreparationTask<assets::ShaderProgramAsset>::Impl {
    enum class Stage : std::uint8_t {
        Vertex,
        Fragment,
        Ready,
    };

    Impl(const assets::AssetManager& assets, ShaderMaterialPreparationOwner& configured_owner,
         assets::ShaderProgramAssetRequest configured_request)
        : owner(configured_owner), request(std::move(configured_request)),
          vertex(assets, request.resolution.vertex.path, "assets.shader_preparation.vertex"),
          fragment(assets, request.resolution.fragment.path, "assets.shader_preparation.fragment")
    {
        const std::uint64_t vertex_size =
            assets::detail::estimated_source_size(assets, request.resolution.vertex.path);
        const std::uint64_t fragment_size =
            assets::detail::estimated_source_size(assets, request.resolution.fragment.path);
        const std::uint64_t total = saturating_add(vertex_size, fragment_size);
        estimate.gpu_bytes = total;
        estimate.temporary_bytes = total;
    }

    ShaderMaterialPreparationOwner& owner;
    assets::ShaderProgramAssetRequest request;
    assets::detail::IncrementalAssetRead vertex;
    assets::detail::IncrementalAssetRead fragment;
    PreparedShaderProgram prepared;
    assets::ResidencyCost estimate;
    Stage stage = Stage::Vertex;
    bool finalized = false;
};

ShaderMaterialPreparationTask<assets::ShaderProgramAsset>::ShaderMaterialPreparationTask(
    const assets::AssetManager& assets, ShaderMaterialPreparationOwner& owner,
    assets::ShaderProgramAssetRequest request)
    : m_impl(std::make_unique<Impl>(assets, owner, std::move(request)))
{
}

ShaderMaterialPreparationTask<assets::ShaderProgramAsset>::~ShaderMaterialPreparationTask() =
    default;

assets::ResidencyCost
ShaderMaterialPreparationTask<assets::ShaderProgramAsset>::estimated_cost_on_owner() const noexcept
{
    return m_impl->estimate;
}

assets::AssetCacheState
ShaderMaterialPreparationTask<assets::ShaderProgramAsset>::cache_state_for_next_step()
    const noexcept
{
    return m_impl->stage == Impl::Stage::Ready ? assets::AssetCacheState::Preparing
                                               : assets::AssetCacheState::Reading;
}

assets::AssetPreparationTelemetry
ShaderMaterialPreparationTask<assets::ShaderProgramAsset>::telemetry_on_owner() const noexcept
{
    return {.compressed_bytes =
                m_impl->vertex.compressed_bytes() + m_impl->fragment.compressed_bytes(),
            .uncompressed_bytes =
                m_impl->vertex.uncompressed_bytes() + m_impl->fragment.uncompressed_bytes()};
}

jobs::JobStepOutcome
ShaderMaterialPreparationTask<assets::ShaderProgramAsset>::step(jobs::JobContext& context) noexcept
{
    if (context.cancellation_requested())
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    if (m_impl->stage == Impl::Stage::Vertex) {
        auto outcome = m_impl->vertex.step(context);
        if (outcome.status == jobs::JobStepStatus::Failed)
            return outcome;
        if (!m_impl->vertex.ready())
            return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
        m_impl->prepared.vertex_bytes = m_impl->vertex.take_bytes();
        m_impl->stage = Impl::Stage::Fragment;
        return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
    }
    if (m_impl->stage == Impl::Stage::Fragment) {
        auto outcome = m_impl->fragment.step(context);
        if (outcome.status == jobs::JobStepStatus::Failed)
            return outcome;
        if (!m_impl->fragment.ready())
            return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
        m_impl->prepared.fragment_bytes = m_impl->fragment.take_bytes();
        m_impl->prepared.request = m_impl->request;
        m_impl->stage = Impl::Stage::Ready;
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    }
    return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
}

core::Result<assets::PreparedAsset<assets::ShaderProgramAsset>, core::Diagnostics>
ShaderMaterialPreparationTask<assets::ShaderProgramAsset>::finalize_on_owner() noexcept
{
    if (m_impl->stage != Impl::Stage::Ready || m_impl->finalized) {
        return preparation_failure<assets::ShaderProgramAsset>(
            "assets.shader_preparation.not_ready",
            "shader program preparation was finalized before it was ready");
    }
    m_impl->finalized = true;
    return m_impl->owner.finalize_shader_program_on_owner(std::move(m_impl->prepared));
}

struct ShaderMaterialPreparationTask<assets::MaterialAsset>::Impl {
    Impl(ShaderMaterialPreparationOwner& configured_owner,
         assets::MaterialAssetRequest configured_request,
         std::optional<MaterialDefinition> configured_material, std::string configured_error)
        : owner(configured_owner), request(std::move(configured_request)),
          material(std::move(configured_material)), error(std::move(configured_error))
    {
        if (material)
            prepared_cpu_bytes = material_prepared_size(*material);
    }

    ShaderMaterialPreparationOwner& owner;
    assets::MaterialAssetRequest request;
    std::optional<MaterialDefinition> material;
    std::string error;
    std::uint64_t prepared_cpu_bytes = 0;
    std::size_t uniform_index = 0;
    std::size_t texture_index = 0;
    bool ready = false;
    bool finalized = false;
};

ShaderMaterialPreparationTask<assets::MaterialAsset>::ShaderMaterialPreparationTask(
    ShaderMaterialPreparationOwner& owner, assets::MaterialAssetRequest request,
    std::optional<MaterialDefinition> material, std::string preparation_error)
    : m_impl(std::make_unique<Impl>(owner, std::move(request), std::move(material),
                                    std::move(preparation_error)))
{
}

ShaderMaterialPreparationTask<assets::MaterialAsset>::~ShaderMaterialPreparationTask() = default;

assets::ResidencyCost
ShaderMaterialPreparationTask<assets::MaterialAsset>::estimated_cost_on_owner() const noexcept
{
    return {.prepared_cpu_bytes = m_impl->prepared_cpu_bytes,
            .temporary_bytes = m_impl->prepared_cpu_bytes};
}

jobs::JobStepOutcome
ShaderMaterialPreparationTask<assets::MaterialAsset>::step(jobs::JobContext& context) noexcept
{
    if (context.cancellation_requested())
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    if (!m_impl->error.empty() || !m_impl->material) {
        return {
            .status = jobs::JobStepStatus::Failed,
            .diagnostics = {{.code = "assets.material_preparation.lookup_failed",
                             .message = m_impl->error.empty() ? "material definition is unavailable"
                                                              : m_impl->error}}};
    }
    if (m_impl->uniform_index < m_impl->material->uniforms.size()) {
        const auto& uniform = m_impl->material->uniforms[m_impl->uniform_index++];
        if (uniform.name.empty()) {
            return {.status = jobs::JobStepStatus::Failed,
                    .diagnostics = {{.code = "assets.material_preparation.invalid_uniform",
                                     .message = "material '" + m_impl->request.id +
                                                "' has an unnamed uniform assignment"}}};
        }
        return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
    }
    if (m_impl->texture_index < m_impl->material->textures.size()) {
        const auto& texture = m_impl->material->textures[m_impl->texture_index++];
        bool renderer_owned = false;
        if (const auto* contract = material_role_contract(to_string(m_impl->material->role));
            contract != nullptr) {
            const auto slot = std::ranges::find_if(contract->samplers, [&](const auto& candidate) {
                return candidate.name == texture.sampler;
            });
            renderer_owned =
                slot != contract->samplers.end() && slot->source_ownership == "renderer";
        }
        if (texture.sampler.empty() || (texture.source.empty() && !renderer_owned)) {
            return {.status = jobs::JobStepStatus::Failed,
                    .diagnostics = {{.code = "assets.material_preparation.invalid_texture",
                                     .message = "material '" + m_impl->request.id +
                                                "' has an incomplete texture assignment"}}};
        }
        return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
    }
    m_impl->ready = true;
    return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
}

core::Result<assets::PreparedAsset<assets::MaterialAsset>, core::Diagnostics>
ShaderMaterialPreparationTask<assets::MaterialAsset>::finalize_on_owner() noexcept
{
    if (!m_impl->ready || m_impl->finalized || !m_impl->material) {
        return preparation_failure<assets::MaterialAsset>(
            "assets.material_preparation.not_ready",
            "material preparation was finalized before it was ready");
    }
    m_impl->finalized = true;
    return m_impl->owner.finalize_material_on_owner(
        std::move(m_impl->request), std::move(*m_impl->material), m_impl->prepared_cpu_bytes);
}

namespace {
template<class T> std::uint64_t allocated_vector_bytes(const std::vector<T>& values)
{
    return static_cast<std::uint64_t>(values.capacity()) * sizeof(T);
}

std::uint64_t model_cpu_bytes(const assets::ModelAsset& asset)
{
    // Account for the owned catalogue, including unused capacity. String
    // storage inside SSO objects is already part of sizeof(T).
    const auto string_bytes = [](const std::string& value) -> std::uint64_t {
        const auto begin = reinterpret_cast<std::uintptr_t>(&value);
        const auto data = reinterpret_cast<std::uintptr_t>(value.data());
        return data >= begin && data - begin < sizeof(value) ? 0 : value.capacity() + 1;
    };
    const auto& model = asset.model;
    std::uint64_t bytes =
        sizeof(asset) + string_bytes(asset.path) + allocated_vector_bytes(model.scenes) +
        allocated_vector_bytes(model.nodes) + allocated_vector_bytes(model.meshes) +
        allocated_vector_bytes(model.materials) + allocated_vector_bytes(model.images) +
        allocated_vector_bytes(model.clips) + allocated_vector_bytes(model.skins) +
        allocated_vector_bytes(asset.mesh_bounds) + allocated_vector_bytes(asset.buffers) +
        allocated_vector_bytes(asset.morph_tracks);
    for (const auto& buffers : asset.buffers)
        for (const auto& primitive : buffers)
            if (primitive.bounds)
                bytes += allocated_vector_bytes(primitive.bounds->morph_deltas);
    for (const auto& tracks : asset.morph_tracks) {
        bytes += allocated_vector_bytes(tracks);
        for (const auto& track : tracks)
            bytes += allocated_vector_bytes(track.keys);
    }
    for (const auto& clip : model.clips)
        bytes += allocated_vector_bytes(clip);
    for (const auto& scene : model.scenes)
        bytes += string_bytes(scene.name) + allocated_vector_bytes(scene.roots);
    for (const auto& skin : model.skins)
        bytes += string_bytes(skin.name) + allocated_vector_bytes(skin.joints);
    for (const auto& node : model.nodes) {
        bytes += string_bytes(node.name) + allocated_vector_bytes(node.children) +
                 allocated_vector_bytes(node.morph_weights) +
                 allocated_vector_bytes(node.joint_envelopes);
        for (const auto& envelope : node.joint_envelopes)
            bytes += envelope.morph_deltas.size() *
                     (sizeof(decltype(envelope.morph_deltas)::value_type) + 4 * sizeof(void*));
    }
    for (const auto& mesh : model.meshes) {
        bytes +=
            allocated_vector_bytes(mesh.primitives) + allocated_vector_bytes(mesh.morph_targets);
        for (const auto& target : mesh.morph_targets)
            bytes += string_bytes(target.name);
        for (const auto& primitive : mesh.primitives) {
            bytes += allocated_vector_bytes(primitive.vertices) +
                     allocated_vector_bytes(primitive.indices) +
                     allocated_vector_bytes(primitive.morph_deltas) +
                     allocated_vector_bytes(primitive.mouth_mask);
            for (const auto& deltas : primitive.morph_deltas)
                bytes += allocated_vector_bytes(deltas);
        }
    }
    for (const auto& material : model.materials)
        bytes += string_bytes(material.name);
    for (const auto& image : model.images)
        bytes += string_bytes(image.mime_type);
    const auto map_bytes = [](const auto& map) {
        return map.size() *
               (sizeof(typename std::decay_t<decltype(map)>::value_type) + 4 * sizeof(void*));
    };
    const auto rig_bytes = [&](const auto& rig) {
        auto cost = map_bytes(rig.bones);
        for (const auto& [name, bone] : rig.bones)
            cost += string_bytes(name);
        return cost;
    };
    if (model.vrm) {
        const auto& vrm = *model.vrm;
        bytes += rig_bytes(vrm.humanoid) + map_bytes(vrm.expressions);
        for (const auto& [name, expression] : vrm.expressions)
            bytes += string_bytes(name) + allocated_vector_bytes(expression.morph_binds) +
                     allocated_vector_bytes(expression.color_binds) +
                     allocated_vector_bytes(expression.texture_binds);
        const auto& meta = vrm.meta;
        for (const auto* field :
             {&meta.name, &meta.version, &meta.copyright_information, &meta.contact_information,
              &meta.third_party_licenses, &meta.license_url, &meta.avatar_permission,
              &meta.commercial_usage, &meta.credit_notation, &meta.modification,
              &meta.other_license_url})
            bytes += string_bytes(*field);
        bytes += allocated_vector_bytes(meta.authors) + allocated_vector_bytes(meta.references);
        for (const auto& author : meta.authors)
            bytes += string_bytes(author);
        for (const auto& reference : meta.references)
            bytes += string_bytes(reference);
    }
    if (model.vrma) {
        const auto& vrma = *model.vrma;
        bytes += rig_bytes(vrma.humanoid) + allocated_vector_bytes(vrma.clips);
        for (const auto& clip : vrma.clips) {
            bytes += string_bytes(clip.name) + allocated_vector_bytes(clip.expressions);
            for (const auto& track : clip.expressions)
                bytes += string_bytes(track.expression) + allocated_vector_bytes(track.keys);
            if (clip.look_at)
                bytes += allocated_vector_bytes(clip.look_at->keys);
        }
    }
    if (model.spring_bones) {
        const auto& spring = *model.spring_bones;
        bytes += allocated_vector_bytes(spring.colliders) +
                 allocated_vector_bytes(spring.collider_groups) +
                 allocated_vector_bytes(spring.springs);
        for (const auto& group : spring.collider_groups)
            bytes += string_bytes(group.name) + allocated_vector_bytes(group.colliders);
        for (const auto& chain : spring.springs)
            bytes += string_bytes(chain.name) + allocated_vector_bytes(chain.joints) +
                     allocated_vector_bytes(chain.collider_groups);
    }
    bytes += allocated_vector_bytes(model.constraints);
    for (const auto& mesh : asset.buffers)
        bytes += allocated_vector_bytes(mesh);
    return bytes;
}

void destroy_model_buffers(assets::ModelAsset& asset)
{
    for (auto& mesh : asset.buffers)
        for (auto& primitive : mesh) {
            const bgfx::VertexBufferHandle vertices{primitive.vertices};
            const bgfx::IndexBufferHandle indices{primitive.indices};
            if (bgfx::isValid(vertices))
                bgfx::destroy(vertices);
            if (bgfx::isValid(indices))
                bgfx::destroy(indices);
            primitive = {};
        }
}
} // namespace

struct ModelPreparationTask::Impl {
    enum class Stage {
        Reading,
        Decode,
        AdmitUpload,
        Ready,
        Finalized
    };
    ModelPreparationOwner& owner;
    assets::ModelAssetRequest request;
    const std::uint64_t source_size;
    assets::detail::IncrementalAssetRead read;
    assets::ResidencyCost estimate;
    std::optional<PreparedModelUpload> prepared;
    Stage stage = Stage::Reading;
    bool awaiting = false;

    Impl(const assets::AssetManager& assets, ModelPreparationOwner& owner,
         assets::ModelAssetRequest request)
        : owner(owner), request(std::move(request)),
          source_size(assets::detail::estimated_source_size(assets, this->request.path)),
          read(assets, this->request.path, "assets.model_preparation",
               std::min(source_size,
                        static_cast<std::uint64_t>(core::prepared_model_max_artifact_bytes)))
    {
        estimate.temporary_bytes = std::min(
            source_size, static_cast<std::uint64_t>(core::prepared_model_max_artifact_bytes));
    }
};

ModelPreparationTask::ModelPreparationTask(const assets::AssetManager& assets,
                                           ModelPreparationOwner& owner,
                                           assets::ModelAssetRequest request)
    : m_impl(std::make_unique<Impl>(assets, owner, std::move(request)))
{
}
ModelPreparationTask::~ModelPreparationTask() = default;

assets::ResidencyCost ModelPreparationTask::estimated_cost_on_owner() const noexcept
{
    return m_impl->estimate;
}

bool ModelPreparationTask::reservation_update_required_on_owner() const noexcept
{
    return m_impl->awaiting;
}

void ModelPreparationTask::reservation_update_granted_on_owner() noexcept
{
    m_impl->awaiting = false;
}

assets::AssetCacheState ModelPreparationTask::cache_state_for_next_step() const noexcept
{
    return m_impl->stage == Impl::Stage::Reading ? assets::AssetCacheState::Reading
                                                 : assets::AssetCacheState::Preparing;
}

assets::AssetPreparationTelemetry ModelPreparationTask::telemetry_on_owner() const noexcept
{
    return {.compressed_bytes = m_impl->read.compressed_bytes(),
            .uncompressed_bytes = m_impl->read.uncompressed_bytes()};
}

jobs::JobStepOutcome ModelPreparationTask::step(jobs::JobContext& context) noexcept
{
    using Stage = Impl::Stage;
    using Status = jobs::JobStepStatus;
    const auto fail = [](std::string code, std::string message) -> jobs::JobStepOutcome {
        return {.status = Status::Failed, .diagnostics = {{std::move(code), std::move(message)}}};
    };
    auto& state = *m_impl;
    if (context.cancellation_requested())
        return {.status = Status::Completed, .diagnostics = {}};
    if (state.awaiting)
        return fail("assets.model_preparation.reservation", "Model resumed without admission.");
    switch (state.stage) {
    case Stage::Reading: {
        if (!state.source_size || state.source_size > core::prepared_model_max_artifact_bytes)
            return fail("assets.model_preparation.source_size", "Invalid prepared Model size.");
        auto outcome = state.read.step(context);
        if (outcome.status == Status::Failed || !state.read.ready())
            return outcome;
        if (state.read.total_bytes() != state.source_size)
            return fail("assets.model_preparation.source_changed", "Prepared Model size changed.");
        // The decoder grows nested vectors of fixed-width records. Reserve a
        // conservative upper bound before parsing untrusted bytes; replace it
        // with measured retained and GPU costs before owner-side allocation.
        state.estimate.temporary_bytes = saturating_add(4096u, state.source_size * 16u);
        state.stage = Stage::Decode;
        state.awaiting = true;
        return {.status = Status::Completed, .diagnostics = {}};
    }
    case Stage::Decode: {
        auto model = core::decode_prepared_model(std::as_bytes(std::span(state.read.bytes())));
        if (!model)
            return {.status = Status::Failed, .diagnostics = {model.error()}};
#if !NOVELTEA_ENABLE_MODEL_VRM
        if (core::prepared_model_requires_vrm(model.value()))
            return fail("model.evaluator_unavailable", "Player lacks model-3d-vrm.");
#endif
#if !NOVELTEA_ENABLE_OZZ_ANIMATION
        for (const auto& clip : model.value().clips) {
            const auto sections = core::inspect_model_clip(clip, model.value().nodes.size());
            if (!sections || !sections->animation.empty())
                return {
                    .status = Status::Failed,
                    .diagnostics = {{"model.evaluator_unavailable", "Player lacks model-3d-ozz."}}};
        }
#endif
        auto& upload = state.prepared.emplace();
        auto& asset = upload.asset;
        asset.path = state.request.path;
        asset.model = std::move(model).value();
        auto morph_tracks = core::decode_model_morph_catalog(asset.model);
        if (!morph_tracks)
            return {.status = Status::Failed,
                    .diagnostics = {{"model.invalid_clip", "Invalid prepared morph catalogue."}}};
        asset.morph_tracks = std::move(*morph_tracks);
        asset.mesh_bounds = core::prepared_model_geometry_bounds(asset.model);
        asset.buffers.resize(asset.model.meshes.size());
        std::uint64_t gpu = 0;
        std::uint64_t scratch = 0;
        for (std::size_t i = 0; i < asset.model.meshes.size(); ++i) {
            const auto& mesh = asset.model.meshes[i];
            asset.buffers[i].resize(mesh.primitives.size());
            for (std::size_t j = 0; j < mesh.primitives.size(); ++j) {
                const auto& primitive = mesh.primitives[j];
                asset.buffers[i][j].bounds = core::prepared_model_primitive_bounds(primitive);
                if (!asset.buffers[i][j].bounds)
                    return {.status = Status::Failed,
                            .diagnostics = {{"model.pose_invalid", "Empty Model primitive."}}};
                const auto index_bytes = primitive.indices.size() * sizeof(std::uint16_t);
                gpu += primitive.vertices.size() * sizeof(core::PreparedModelVertex) + index_bytes;
                scratch = std::max(scratch, static_cast<std::uint64_t>(index_bytes));
            }
        }
        upload.cost = {.prepared_cpu_bytes = model_cpu_bytes(asset), .gpu_bytes = gpu};
        state.estimate = upload.cost;
        // bgfx::copy retains upload copies until the render thread consumes
        // the commands. Reserve those bytes and one conversion scratch buffer.
        state.estimate.temporary_bytes = upload.cost.prepared_cpu_bytes + gpu + scratch;
        (void)state.read.take_bytes();
        state.stage = Stage::AdmitUpload;
        state.awaiting = true;
        return {.status = Status::Completed, .diagnostics = {}};
    }
    case Stage::AdmitUpload:
        state.stage = Stage::Ready;
        return {.status = Status::Completed, .diagnostics = {}};
    case Stage::Ready:
        return {.status = Status::Completed, .diagnostics = {}};
    case Stage::Finalized:
        return fail("assets.model_preparation.finalized", "Model preparation already finalized.");
    }
    return fail("assets.model_preparation.invalid_state", "Invalid Model preparation state.");
}

core::Result<assets::PreparedAsset<assets::ModelAsset>, core::Diagnostics>
ModelPreparationTask::finalize_on_owner() noexcept
{
    if (m_impl->stage != Impl::Stage::Ready || !m_impl->prepared)
        return preparation_failure<assets::ModelAsset>("assets.model_preparation.not_ready",
                                                       "Model upload is not admitted.");
    m_impl->stage = Impl::Stage::Finalized;
    return m_impl->owner.finalize_model_on_owner(std::move(*m_impl->prepared));
}

BgfxTypedAssetLoader::BgfxTypedAssetLoader(const assets::AssetManager& assets)
    : m_assets(assets), m_native_video(std::make_unique<NativeVideoTextureLoader>(assets))
{
}

BgfxTypedAssetLoader::~BgfxTypedAssetLoader()
{
    m_assets.bind_hotspot_mask_loader(nullptr);
    m_assets.bind_texture_loader(nullptr);
    m_assets.bind_model_loader(nullptr);
    m_assets.bind_shader_program_loader(nullptr);
    m_assets.bind_material_loader(nullptr);
}

void BgfxTypedAssetLoader::set_shader_material_project(const ShaderMaterialProject* project)
{
    m_shader_materials = project;
}

void BgfxTypedAssetLoader::set_fallback_texture(bgfx::TextureHandle texture)
{
    m_fallback_texture = texture;
}

std::unique_ptr<assets::AssetPreparationTask<assets::TextureAsset>>
BgfxTypedAssetLoader::create_texture_preparation_task(const assets::TextureAssetRequest& request)
{
    auto& owner = static_cast<TexturePreparationOwner&>(*this);
    if (request.video_sample) {
#ifdef __EMSCRIPTEN__
        return make_web_video_texture_task(m_assets, request);
#else
        return m_native_video->create_task(request);
#endif
    }
    return std::make_unique<TexturePreparationTask>(m_assets, owner, request);
}

std::unique_ptr<assets::AssetPreparationTask<assets::HotspotMaskAsset>>
BgfxTypedAssetLoader::create_hotspot_mask_preparation_task(
    const assets::HotspotMaskAssetRequest& request)
{
    auto& owner = static_cast<HotspotMaskPreparationOwner&>(*this);
    return std::make_unique<HotspotMaskPreparationTask>(owner, request);
}

std::unique_ptr<assets::AssetPreparationTask<assets::ModelAsset>>
BgfxTypedAssetLoader::create_model_preparation_task(const assets::ModelAssetRequest& request)
{
    return std::make_unique<ModelPreparationTask>(
        m_assets, static_cast<ModelPreparationOwner&>(*this), request);
}

core::Result<assets::PreparedAsset<assets::ModelAsset>, core::Diagnostics>
BgfxTypedAssetLoader::finalize_model_on_owner(PreparedModelUpload prepared) noexcept
{
    auto& asset = prepared.asset;
    using Output = core::Result<assets::PreparedAsset<assets::ModelAsset>, core::Diagnostics>;
    if (asset.model.animation_only)
        return Output::success(
            {.asset = std::move(asset), .cost = prepared.cost, .destroy_on_owner = {}});
    const auto layout = engine_3d_vertex_layout();
    static_assert(sizeof(core::PreparedModelVertex) == 16 * sizeof(float) + 20);
    if (layout.getStride() != sizeof(core::PreparedModelVertex))
        return preparation_failure<assets::ModelAsset>("assets.model_preparation.vertex_layout",
                                                       "Unsupported Model vertex layout.");
    for (std::size_t i = 0; i < asset.model.meshes.size(); ++i)
        for (std::size_t j = 0; j < asset.model.meshes[i].primitives.size(); ++j) {
            const auto& primitive = asset.model.meshes[i].primitives[j];
            auto& buffers = asset.buffers[i][j];
            const auto vertices = bgfx::createVertexBuffer(
                bgfx::copy(primitive.vertices.data(),
                           static_cast<std::uint32_t>(primitive.vertices.size() *
                                                      sizeof(core::PreparedModelVertex))),
                layout);
            buffers.vertices = vertices.idx;
            if (bgfx::isValid(vertices)) {
                std::vector<std::uint16_t> indices(primitive.indices.begin(),
                                                   primitive.indices.end());
                buffers.indices =
                    bgfx::createIndexBuffer(
                        bgfx::copy(indices.data(), static_cast<std::uint32_t>(
                                                       indices.size() * sizeof(std::uint16_t))))
                        .idx;
            }
            if (!bgfx::isValid(vertices) ||
                !bgfx::isValid(bgfx::IndexBufferHandle{buffers.indices})) {
                destroy_model_buffers(asset);
                return preparation_failure<assets::ModelAsset>(
                    "assets.model_preparation.buffer_create_failed",
                    "Could not create immutable Model geometry buffers.");
            }
        }
    return Output::success({.asset = std::move(asset),
                            .cost = prepared.cost,
                            .destroy_on_owner = destroy_model_buffers});
}

std::unique_ptr<assets::AssetPreparationTask<assets::ShaderProgramAsset>>
BgfxTypedAssetLoader::create_shader_program_preparation_task(
    const assets::ShaderProgramAssetRequest& request)
{
    auto& owner = static_cast<ShaderMaterialPreparationOwner&>(*this);
    return std::make_unique<ShaderMaterialPreparationTask<assets::ShaderProgramAsset>>(
        m_assets, owner, request);
}

std::unique_ptr<assets::AssetPreparationTask<assets::MaterialAsset>>
BgfxTypedAssetLoader::create_material_preparation_task(const assets::MaterialAssetRequest& request)
{
    auto& owner = static_cast<ShaderMaterialPreparationOwner&>(*this);
    if (!m_shader_materials) {
        return std::make_unique<ShaderMaterialPreparationTask<assets::MaterialAsset>>(
            owner, request, std::nullopt,
            "no shader material project bound to typed material loader");
    }
    auto parsed = parse_material_id(request.id);
    if (!parsed.id) {
        return std::make_unique<ShaderMaterialPreparationTask<assets::MaterialAsset>>(
            owner, request, std::nullopt, "invalid material id '" + request.id + "'");
    }
    const MaterialDefinition* material = find_material(*m_shader_materials, *parsed.id);
    if (!material) {
        return std::make_unique<ShaderMaterialPreparationTask<assets::MaterialAsset>>(
            owner, request, std::nullopt, "unknown material id '" + request.id + "'");
    }
    return std::make_unique<ShaderMaterialPreparationTask<assets::MaterialAsset>>(owner, request,
                                                                                  *material);
}

core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>
BgfxTypedAssetLoader::finalize_texture_on_owner(PreparedTextureUpload prepared) noexcept
{
    if (prepared.request.path.empty()) {
        if (!bgfx::isValid(m_fallback_texture)) {
            return preparation_failure<assets::TextureAsset>(
                "assets.texture_preparation.no_fallback",
                "empty texture path and no fallback texture is available");
        }
        return core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>::
            success({.asset = assets::TextureAsset{.handle = m_fallback_texture.idx,
                                                   .path = "<fallback>",
                                                   .sampler = prepared.request.sampler,
                                                   .alpha_coverage = std::nullopt},
                     .cost = {},
                     .destroy_on_owner = {}});
    }
    if (prepared.bytes.empty() || prepared.mip_count == 0 || prepared.width == 0 ||
        prepared.height == 0 || prepared.bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
        return preparation_failure<assets::TextureAsset>(
            "assets.texture_preparation.invalid_upload",
            "prepared texture upload is invalid for '" + prepared.request.path + "'");
    }

    const std::uint64_t gpu_bytes = prepared.bytes.size();
    const std::uint64_t alpha_bytes =
        prepared.alpha_coverage ? prepared.alpha_coverage->retained_bytes() : 0u;
    const auto mask_bytes =
        prepared.region_mask_coverage ? prepared.region_mask_coverage->retained_bytes() : 0u;
    const auto format =
        prepared.request.region_highlight ? bgfx::TextureFormat::R8 : bgfx::TextureFormat::RGBA8;
    const auto sampler =
        prepared.request.model_sampling
            ? model_texture_sampler_flags(*prepared.request.model_sampling)
            : bgfx_sampler_flags(assets::physical_texture_sampler(prepared.request.sampler));
    const auto flags =
        sampler | (texture_request_color_space(prepared.request) == assets::TextureColorSpace::Srgb
                       ? BGFX_TEXTURE_SRGB
                       : 0u);
    if (prepared.request.region_highlight &&
        (prepared.request.sampler != MaterialTextureSampler::ClampNearest ||
         prepared.bytes.size() != static_cast<std::size_t>(prepared.width) * prepared.height ||
         !bgfx::isTextureValid(0, false, 1, format, sampler)))
        return preparation_failure<assets::TextureAsset>(
            "assets.region_highlight.invalid_upload",
            "Input Region mask requires a valid Nearest-sampled R8 texture");
    if (prepared.request.model_sampling && !bgfx::isTextureValid(0, false, 1, format, flags))
        return preparation_failure<assets::TextureAsset>(
            "assets.model_texture.unsupported_sampling",
            "Model texture sampling or color space is unsupported on this device.");
    const bgfx::TextureHandle handle = bgfx::createTexture2D(
        prepared.width, prepared.height, prepared.mip_count > 1, 1, format, flags,
        bgfx::copy(prepared.bytes.data(), static_cast<std::uint32_t>(prepared.bytes.size())));
    if (!bgfx::isValid(handle)) {
        return preparation_failure<assets::TextureAsset>(
            "assets.texture_preparation.bgfx_create_failed",
            "bgfx failed to create prepared texture '" + prepared.request.path + "'");
    }

    return core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>::success(
        {.asset =
             assets::TextureAsset{.handle = handle.idx,
                                  .path = std::move(prepared.request.path),
                                  .width = prepared.width,
                                  .height = prepared.height,
                                  .sampler =
                                      assets::physical_texture_sampler(prepared.request.sampler),
                                  .mip_count = prepared.mip_count,
                                  .alpha_coverage = std::move(prepared.alpha_coverage),
                                  .region_mask_coverage = std::move(prepared.region_mask_coverage),
                                  .region_highlight = prepared.request.region_highlight,
                                  .model_sampling = prepared.request.model_sampling},
         .cost = {.prepared_cpu_bytes = saturating_add(alpha_bytes, mask_bytes),
                  .gpu_bytes = gpu_bytes},
         .destroy_on_owner = [](assets::TextureAsset& asset) {
             const bgfx::TextureHandle resident{asset.handle};
             if (bgfx::isValid(resident))
                 bgfx::destroy(resident);
             asset.handle = assets::invalid_typed_asset_handle;
         }});
}

core::Result<assets::PreparedAsset<assets::HotspotMaskAsset>, core::Diagnostics>
BgfxTypedAssetLoader::finalize_hotspot_mask_on_owner(PreparedHotspotMaskUpload prepared) noexcept
{
    constexpr std::uint64_t flags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP |
                                    BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT |
                                    BGFX_SAMPLER_MIP_POINT;
    if (!bgfx::isTextureValid(0, false, 1, bgfx::TextureFormat::R8, flags)) {
        return preparation_failure<assets::HotspotMaskAsset>(
            "assets.hotspot_mask.r8_unsupported",
            "active renderer does not support sampled R8 hotspot masks");
    }
    const auto expected =
        static_cast<std::size_t>(prepared.request.width) * prepared.request.height;
    if (prepared.request.width == 0 || prepared.request.height == 0 ||
        prepared.bytes.size() != expected ||
        prepared.bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
        return preparation_failure<assets::HotspotMaskAsset>(
            "assets.hotspot_mask.invalid_upload",
            "prepared hotspot mask upload does not match its dimensions");
    }
    const auto handle = bgfx::createTexture2D(
        prepared.request.width, prepared.request.height, false, 1, bgfx::TextureFormat::R8, flags,
        bgfx::copy(prepared.bytes.data(), static_cast<std::uint32_t>(prepared.bytes.size())));
    if (!bgfx::isValid(handle)) {
        return preparation_failure<assets::HotspotMaskAsset>(
            "assets.hotspot_mask.create_failed", "bgfx could not create the hotspot mask texture");
    }
    return core::Result<assets::PreparedAsset<assets::HotspotMaskAsset>, core::Diagnostics>::
        success({.asset = assets::HotspotMaskAsset{.owner = std::move(prepared.request.owner),
                                                   .handle = handle.idx,
                                                   .width = prepared.request.width,
                                                   .height = prepared.request.height},
                 .cost = {.gpu_bytes = expected},
                 .destroy_on_owner = [](assets::HotspotMaskAsset& asset) {
                     const bgfx::TextureHandle resident{asset.handle};
                     if (bgfx::isValid(resident))
                         bgfx::destroy(resident);
                     asset.handle = assets::invalid_typed_asset_handle;
                 }});
}

core::Result<assets::PreparedAsset<assets::ShaderProgramAsset>, core::Diagnostics>
BgfxTypedAssetLoader::finalize_shader_program_on_owner(PreparedShaderProgram prepared) noexcept
{
    if (prepared.vertex_bytes.empty() || prepared.fragment_bytes.empty() ||
        prepared.vertex_bytes.size() > std::numeric_limits<std::uint32_t>::max() ||
        prepared.fragment_bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
        return preparation_failure<assets::ShaderProgramAsset>(
            "assets.shader_preparation.invalid_binary",
            "prepared shader program contains an empty or oversized compiled binary");
    }

    const bgfx::ShaderHandle vertex = bgfx::createShader(bgfx::copy(
        prepared.vertex_bytes.data(), static_cast<std::uint32_t>(prepared.vertex_bytes.size())));
    if (!bgfx::isValid(vertex)) {
        return preparation_failure<assets::ShaderProgramAsset>(
            "assets.shader_preparation.vertex_create_failed",
            "bgfx failed to create vertex shader '" + prepared.request.resolution.vertex.path +
                "'");
    }
    const bgfx::ShaderHandle fragment =
        bgfx::createShader(bgfx::copy(prepared.fragment_bytes.data(),
                                      static_cast<std::uint32_t>(prepared.fragment_bytes.size())));
    if (!bgfx::isValid(fragment)) {
        bgfx::destroy(vertex);
        return preparation_failure<assets::ShaderProgramAsset>(
            "assets.shader_preparation.fragment_create_failed",
            "bgfx failed to create fragment shader '" + prepared.request.resolution.fragment.path +
                "'");
    }
    const bgfx::ProgramHandle program = bgfx::createProgram(vertex, fragment, true);
    if (!bgfx::isValid(program)) {
        bgfx::destroy(vertex);
        bgfx::destroy(fragment);
        return preparation_failure<assets::ShaderProgramAsset>(
            "assets.shader_preparation.program_create_failed",
            "bgfx failed to create prepared shader program");
    }

    const std::uint64_t gpu_bytes =
        saturating_add(prepared.vertex_bytes.size(), prepared.fragment_bytes.size());
    return core::Result<assets::PreparedAsset<assets::ShaderProgramAsset>, core::Diagnostics>::
        success(
            {.asset = assets::ShaderProgramAsset{.handle = program.idx,
                                                 .key = std::move(prepared.request.resolution.key)},
             .cost = {.gpu_bytes = gpu_bytes},
             .destroy_on_owner = [](assets::ShaderProgramAsset& asset) {
                 const bgfx::ProgramHandle resident{asset.handle};
                 if (bgfx::isValid(resident))
                     bgfx::destroy(resident);
                 asset.handle = assets::invalid_typed_asset_handle;
             }});
}

core::Result<assets::PreparedAsset<assets::MaterialAsset>, core::Diagnostics>
BgfxTypedAssetLoader::finalize_material_on_owner(assets::MaterialAssetRequest request,
                                                 MaterialDefinition material,
                                                 std::uint64_t prepared_cpu_bytes) noexcept
{
    auto owned = std::make_unique<MaterialDefinition>(std::move(material));
    MaterialDefinition* definition = owned.release();
    return core::Result<assets::PreparedAsset<assets::MaterialAsset>, core::Diagnostics>::success(
        {.asset = assets::MaterialAsset{.definition = definition, .id = std::move(request.id)},
         .cost = {.prepared_cpu_bytes = prepared_cpu_bytes},
         .destroy_on_owner = [](assets::MaterialAsset& asset) {
             delete asset.definition;
             asset.definition = nullptr;
         }});
}

} // namespace noveltea::bgfx_backend
