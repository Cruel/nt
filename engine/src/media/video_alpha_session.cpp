#include "media/video_alpha_session.hpp"

#include <bgfx/bgfx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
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
        constexpr std::uint64_t flags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP |
                                        BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT |
                                        BGFX_SAMPLER_MIP_POINT;
        // Retain three independently uploaded masks: avoid overwriting a
        // previous submitted draw while bgfx has frames in flight.
        for (auto& texture : m_textures) {
            texture =
                bgfx::createTexture2D(width, height, false, 1, bgfx::TextureFormat::R8, flags);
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
    std::array<bgfx::TextureHandle, 3> m_textures{
        {BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE}};
    std::size_t m_current = 2;
    mutable std::array<std::weak_ptr<const SpriteVideoAlphaSample>, 3> m_replay_pages;
    bool m_presented = false;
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

} // namespace noveltea::media
