#include "media/video_alpha_session.hpp"

#include <bgfx/bgfx.h>
#include <bimg/bimg.h>
#include <bimg/decode.h>
#include <bx/allocator.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

namespace noveltea::media {
namespace {
std::optional<float> sample_alpha(std::span<const std::uint8_t> alpha, std::uint16_t width,
                                  std::uint16_t height, float u, float v) noexcept
{
    if (alpha.empty() || !std::isfinite(u) || !std::isfinite(v) || u < 0.0f || v < 0.0f ||
        u > 1.0f || v > 1.0f)
        return std::nullopt;
    const auto x =
        std::min(static_cast<std::uint32_t>(u * width), static_cast<std::uint32_t>(width - 1));
    const auto y =
        std::min(static_cast<std::uint32_t>(v * height), static_cast<std::uint32_t>(height - 1));
    return alpha[static_cast<std::size_t>(y) * width + x] / 255.0f;
}

class PinnedAlphaSample final : public SpriteVideoAlphaSample {
public:
    PinnedAlphaSample(Texture page, std::uint16_t width, std::uint16_t height,
                      std::span<const std::uint8_t> alpha)
        : m_texture(page), m_width(width), m_height(height), m_alpha(alpha.begin(), alpha.end())
    {
    }
    Texture texture() const noexcept override { return m_texture; }
    std::optional<float> alpha_at(float u, float v) const noexcept override
    {
        return sample_alpha(m_alpha, m_width, m_height, u, v);
    }
    std::array<std::uint32_t, 2> alpha_extent() const noexcept override
    {
        return {m_width, m_height};
    }

private:
    Texture m_texture;
    std::uint16_t m_width, m_height;
    std::vector<std::uint8_t> m_alpha;
};

constexpr std::uint64_t alpha_sampler_flags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP |
                                              BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT |
                                              BGFX_SAMPLER_MIP_POINT;

using AlphaPages = std::array<bgfx::TextureHandle, 3>;
constexpr AlphaPages invalid_pages{{BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE}};

class ThresholdPages final : public SpriteVideoAlphaHighlight {
public:
    ThresholdPages(AlphaPages source, std::uint8_t threshold, std::shared_ptr<const void> residency)
        : m_source(source), m_threshold(threshold), m_residency(std::move(residency))
    {
    }
    ~ThresholdPages() override
    {
        for (auto handle : m_masks)
            if (bgfx::isValid(handle))
                bgfx::destroy(handle);
    }
    bool allocate(std::uint16_t width, std::uint16_t height)
    {
        for (auto& handle : m_masks) {
            handle = bgfx::createTexture2D(width, height, false, 1, bgfx::TextureFormat::R8,
                                           alpha_sampler_flags);
            if (!bgfx::isValid(handle))
                return false;
        }
        return true;
    }
    void upload(std::size_t page, std::uint16_t width, std::uint16_t height,
                std::span<const std::uint8_t> alpha)
    {
        // The CPU picker compares alpha / 255.f against the authored
        // threshold. The canonical byte cutoff is calculated with that
        // exact predicate, not an independently rounded GPU threshold.
        const auto* memory = bgfx::alloc(static_cast<std::uint32_t>(alpha.size()));
        std::transform(alpha.begin(), alpha.end(), memory->data, [&](std::uint8_t value) {
            return static_cast<std::uint8_t>(value >= m_threshold ? 255 : 0);
        });
        bgfx::updateTexture2D(m_masks[page], 0, 0, 0, 0, width, height, memory);
        m_uploaded[page] = true;
    }
    std::optional<Texture> mask(Texture alpha_page) const noexcept override
    {
        for (std::size_t i = 0; i < m_source.size(); ++i)
            if (m_uploaded[i] && m_source[i].idx == alpha_page.handle)
                return Texture{m_masks[i].idx};
        return std::nullopt;
    }

private:
    AlphaPages m_source;
    AlphaPages m_masks = invalid_pages;
    std::array<bool, 3> m_uploaded{};
    std::uint8_t m_threshold;
    std::shared_ptr<const void> m_residency;
};

class BgfxVideoAlphaSession final : public VideoAlphaSession {
public:
    ~BgfxVideoAlphaSession() override
    {
        for (auto handle : m_textures)
            if (bgfx::isValid(handle))
                bgfx::destroy(handle);
    }

    bool open(std::span<const std::uint8_t> bytes, std::uint16_t width, std::uint16_t height,
              std::uint64_t duration_ms, std::string& error)
    {
        if (!m_decoder.open(bytes, width, height, duration_ms, error))
            return false;
        if (!bgfx::isTextureValid(0, false, 1, bgfx::TextureFormat::R8, BGFX_TEXTURE_NONE)) {
            error = "The active GPU backend cannot allocate R8 video alpha textures.";
            return false;
        }
        // Retain three independently uploaded masks: avoid overwriting a
        // previous submitted draw while bgfx has frames in flight.
        for (auto& texture : m_textures) {
            texture = bgfx::createTexture2D(width, height, false, 1, bgfx::TextureFormat::R8,
                                            alpha_sampler_flags);
            if (!bgfx::isValid(texture)) {
                error = "GPU allocation failed for video alpha R8 plane.";
                return false;
            }
        }
        return true;
    }

    bool sample(std::uint64_t time_ms, std::string& error) override
    {
        const auto page = next_page();
        if (!page) {
            error = "All video alpha pages are retained by presentation.";
            return false;
        }
        bool changed = false;
        if (!m_decoder.sample(time_ms, changed, error))
            return false;
        if (!changed)
            return true;
        m_current = *page;
        const auto bytes = m_decoder.alpha();
        if (bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
            error = "Video alpha mask exceeds GPU upload limit.";
            return false;
        }
        bgfx::updateTexture2D(m_textures[m_current], 0, 0, 0, 0, m_decoder.width(),
                              m_decoder.height(),
                              bgfx::copy(bytes.data(), static_cast<std::uint32_t>(bytes.size())));
        for (auto it = m_highlights.begin(); it != m_highlights.end();) {
            if (auto masks = it->second.lock()) {
                masks->upload(m_current, m_decoder.width(), m_decoder.height(), bytes);
                ++it;
            } else
                it = m_highlights.erase(it);
        }
        m_presented = true;
        ++m_uploads;
        return true;
    }

    Texture texture() const noexcept override
    {
        return m_presented ? Texture{m_textures[m_current].idx} : Texture{};
    }

    std::optional<float> alpha_at(float u, float v) const noexcept override
    {
        return m_presented
                   ? sample_alpha(m_decoder.alpha(), m_decoder.width(), m_decoder.height(), u, v)
                   : std::nullopt;
    }

    bool can_advance() const noexcept override { return next_page().has_value(); }
    std::shared_ptr<const SpriteVideoAlphaSample> retain_sample() const override
    {
        if (!m_presented)
            return {};
        auto sample = m_replay_pages[m_current].lock();
        if (!sample) {
            sample = std::make_shared<PinnedAlphaSample>(texture(), m_decoder.width(),
                                                         m_decoder.height(), m_decoder.alpha());
            m_replay_pages[m_current] = sample;
        }
        return sample;
    }

    bool ready() const noexcept override { return m_presented; }
    std::uint64_t upload_count() const noexcept override { return m_uploads; }
    std::uint16_t width() const noexcept override { return m_decoder.width(); }
    std::uint16_t height() const noexcept override { return m_decoder.height(); }

    std::shared_ptr<const SpriteVideoAlphaHighlight>
    prepare_highlight(float threshold, assets::AssetManager& assets, std::string& error) override
    {
        if (!std::isfinite(threshold) || threshold < 0 || threshold > 1) {
            error = "Invalid video alpha highlight threshold.";
            return {};
        }
        unsigned cutoff = 0;
        while (cutoff < 255 && static_cast<float>(cutoff) / 255.f < threshold)
            ++cutoff;
        const auto key = static_cast<std::uint8_t>(cutoff);
        if (const auto found = m_highlights.find(key); found != m_highlights.end())
            if (auto existing = found->second.lock())
                return existing;
        auto residency = assets.retain_video_alpha_highlight_residency_on_owner(
            std::uint64_t{m_decoder.width()} * m_decoder.height() * m_textures.size());
        if (!residency) {
            error = "Video alpha highlight residency is unavailable.";
            return {};
        }
        auto result = std::make_shared<ThresholdPages>(m_textures, key, std::move(residency));
        if (!result->allocate(m_decoder.width(), m_decoder.height())) {
            error = "GPU allocation failed for video alpha highlight masks.";
            return {};
        }
        if (m_presented)
            result->upload(m_current, m_decoder.width(), m_decoder.height(), m_decoder.alpha());
        m_highlights[key] = result;
        return result;
    }

private:
    std::optional<std::size_t> next_page() const noexcept
    {
        for (std::size_t offset = 1; offset < m_textures.size(); ++offset) {
            const auto page = (m_current + offset) % m_textures.size();
            if (m_replay_pages[page].expired())
                return page;
        }
        return std::nullopt;
    }
    AnimatedWebpAlpha m_decoder;
    AlphaPages m_textures = invalid_pages;
    std::map<std::uint8_t, std::weak_ptr<ThresholdPages>> m_highlights;
    std::size_t m_current = 2;
    mutable std::array<std::weak_ptr<const SpriteVideoAlphaSample>, 3> m_replay_pages;
    bool m_presented = false;
    std::uint64_t m_uploads = 0;
};

class StaticHighlight final : public SpriteVideoAlphaHighlight {
public:
    StaticHighlight(bgfx::TextureHandle source, bgfx::TextureHandle mask,
                    std::shared_ptr<const void> residency)
        : m_source(source), m_mask(mask), m_residency(std::move(residency))
    {
    }
    ~StaticHighlight() override
    {
        if (bgfx::isValid(m_mask))
            bgfx::destroy(m_mask);
    }
    std::optional<Texture> mask(Texture alpha_page) const noexcept override
    {
        if (bgfx::isValid(m_mask) && m_source.idx == alpha_page.handle)
            return Texture{m_mask.idx};
        return std::nullopt;
    }

private:
    bgfx::TextureHandle m_source = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle m_mask = BGFX_INVALID_HANDLE;
    std::shared_ptr<const void> m_residency;
};

class BgfxStaticImageAlphaSession final : public VideoAlphaSession {
public:
    ~BgfxStaticImageAlphaSession() override
    {
        if (bgfx::isValid(m_texture))
            bgfx::destroy(m_texture);
    }

    bool open(std::span<const std::uint8_t> bytes, std::string& error)
    {
        if (bytes.empty() || bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
            error = "External image mask bytes are empty or exceed decode limits.";
            return false;
        }
        bx::DefaultAllocator allocator;
        bimg::ImageContainer* image =
            bimg::imageParse(&allocator, bytes.data(), static_cast<std::uint32_t>(bytes.size()));
        // Converting to RGBA8 leaves the missing channels of a grayscale image at zero.
        const auto source_format = image ? image->m_format : bimg::TextureFormat::Unknown;
        const bool gray =
            source_format == bimg::TextureFormat::R8 || source_format == bimg::TextureFormat::R16;
        const bool gray_alpha =
            source_format == bimg::TextureFormat::RG8 || source_format == bimg::TextureFormat::RG16;
        if (image && source_format != bimg::TextureFormat::RGBA8) {
            auto* converted =
                bimg::imageConvert(&allocator, bimg::TextureFormat::RGBA8, *image, false);
            bimg::imageFree(image);
            image = converted;
        }
        if (!image) {
            error = "bimg could not decode external image mask.";
            return false;
        }
        bimg::ImageMip base_mip{};
        const bool valid =
            !image->m_cubeMap && image->m_width > 0 && image->m_height > 0 &&
            image->m_width <= 8192 && image->m_height <= 8192 &&
            bimg::imageGetNumSlices(*image) == 1 &&
            bimg::imageGetRawData(*image, 0, 0, image->m_data, image->m_size, base_mip) &&
            base_mip.m_format == bimg::TextureFormat::RGBA8;
        if (!valid) {
            bimg::imageFree(image);
            error = "External image mask is not a supported 2D RGBA8 image within 8192x8192.";
            return false;
        }
        m_width = static_cast<std::uint16_t>(base_mip.m_width);
        m_height = static_cast<std::uint16_t>(base_mip.m_height);
        const std::size_t pixel_count = static_cast<std::size_t>(m_width) * m_height;
        m_alpha.resize(pixel_count);
        const auto* rgba = static_cast<const std::uint8_t*>(base_mip.m_data);
        for (std::size_t i = 0; i < pixel_count; ++i) {
            const float r = rgba[i * 4 + 0];
            const float g = rgba[i * 4 + 1];
            const float b = rgba[i * 4 + 2];
            const float a = (gray_alpha ? g : rgba[i * 4 + 3]) / 255.0f;
            const float luma = gray || gray_alpha ? r : 0.2126f * r + 0.7152f * g + 0.0722f * b;
            m_alpha[i] = static_cast<std::uint8_t>(std::clamp(std::lround(luma * a), 0l, 255l));
        }
        bimg::imageFree(image);

        if (!bgfx::isTextureValid(0, false, 1, bgfx::TextureFormat::R8, BGFX_TEXTURE_NONE)) {
            error = "The active GPU backend cannot allocate R8 video alpha textures.";
            return false;
        }
        const auto* memory = bgfx::copy(m_alpha.data(), static_cast<std::uint32_t>(m_alpha.size()));
        m_texture = bgfx::createTexture2D(m_width, m_height, false, 1, bgfx::TextureFormat::R8,
                                          alpha_sampler_flags, memory);
        if (!bgfx::isValid(m_texture)) {
            error = "GPU allocation failed for external image mask R8 plane.";
            return false;
        }
        m_uploads = 1;
        return true;
    }

    bool sample(std::uint64_t, std::string&) override { return true; }
    Texture texture() const noexcept override
    {
        return bgfx::isValid(m_texture) ? Texture{m_texture.idx} : Texture{};
    }
    std::optional<float> alpha_at(float u, float v) const noexcept override
    {
        return bgfx::isValid(m_texture) ? sample_alpha(m_alpha, m_width, m_height, u, v)
                                        : std::nullopt;
    }
    bool ready() const noexcept override { return bgfx::isValid(m_texture); }
    std::uint64_t upload_count() const noexcept override { return m_uploads; }
    bool can_advance() const noexcept override { return true; }
    std::uint16_t width() const noexcept override { return m_width; }
    std::uint16_t height() const noexcept override { return m_height; }
    std::shared_ptr<const SpriteVideoAlphaSample> retain_sample() const override
    {
        if (!bgfx::isValid(m_texture))
            return {};
        auto sample = m_replay.lock();
        if (!sample) {
            sample = std::make_shared<PinnedAlphaSample>(texture(), m_width, m_height, m_alpha);
            m_replay = sample;
        }
        return sample;
    }
    std::shared_ptr<const SpriteVideoAlphaHighlight>
    prepare_highlight(float threshold, assets::AssetManager& assets, std::string& error) override
    {
        if (!std::isfinite(threshold) || threshold < 0 || threshold > 1) {
            error = "Invalid video alpha highlight threshold.";
            return {};
        }
        unsigned cutoff = 0;
        while (cutoff < 255 && static_cast<float>(cutoff) / 255.f < threshold)
            ++cutoff;
        const auto key = static_cast<std::uint8_t>(cutoff);
        if (const auto found = m_highlights.find(key); found != m_highlights.end())
            if (auto existing = found->second.lock())
                return existing;
        auto residency = assets.retain_video_alpha_highlight_residency_on_owner(
            std::uint64_t{m_width} * m_height);
        if (!residency) {
            error = "Video alpha highlight residency is unavailable.";
            return {};
        }
        const auto* memory = bgfx::alloc(static_cast<std::uint32_t>(m_alpha.size()));
        std::transform(m_alpha.begin(), m_alpha.end(), memory->data, [&](std::uint8_t value) {
            return static_cast<std::uint8_t>(value >= key ? 255 : 0);
        });
        const auto mask = bgfx::createTexture2D(
            m_width, m_height, false, 1, bgfx::TextureFormat::R8, alpha_sampler_flags, memory);
        if (!bgfx::isValid(mask)) {
            error = "GPU allocation failed for external image mask highlight.";
            return {};
        }
        auto result = std::make_shared<StaticHighlight>(m_texture, mask, std::move(residency));
        m_highlights[key] = result;
        return result;
    }

private:
    bgfx::TextureHandle m_texture = BGFX_INVALID_HANDLE;
    std::uint16_t m_width = 0;
    std::uint16_t m_height = 0;
    std::vector<std::uint8_t> m_alpha;
    std::map<std::uint8_t, std::weak_ptr<StaticHighlight>> m_highlights;
    mutable std::weak_ptr<const SpriteVideoAlphaSample> m_replay;
    std::uint64_t m_uploads = 0;
};
} // namespace

std::unique_ptr<VideoAlphaSession>
make_video_alpha_session(std::span<const std::uint8_t> bytes, std::uint16_t width,
                         std::uint16_t height, std::uint64_t duration_ms, std::string& error)
{
    auto session = std::make_unique<BgfxVideoAlphaSession>();
    if (!session->open(bytes, width, height, duration_ms, error))
        return nullptr;
    return session;
}

std::unique_ptr<VideoAlphaSession>
make_static_image_video_alpha_session(std::span<const std::uint8_t> bytes, std::string& error)
{
    auto session = std::make_unique<BgfxStaticImageAlphaSession>();
    if (!session->open(bytes, error))
        return nullptr;
    return session;
}

} // namespace noveltea::media
