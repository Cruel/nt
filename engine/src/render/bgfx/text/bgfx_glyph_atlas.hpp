#pragma once

#include "text/text_engine.hpp"

#include <bgfx/bgfx.h>

#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace noveltea::bgfx_backend {

enum class GlyphAtlasFormat {
    R8,
    Rgba8
};

struct GlyphCacheKey {
    uint32_t font = 0;
    uint32_t glyph_id = 0;
    uint32_t pixel_size = 0;
    uint32_t synthetic_style = TextFontRegular;
    uint8_t subpixel_phase = 0;
    text::GlyphRasterMode mode = text::GlyphRasterMode::Grayscale;
    bool sdf_fallback = false;

    [[nodiscard]] friend bool operator==(const GlyphCacheKey&, const GlyphCacheKey&) = default;
};

struct GlyphCacheKeyHash {
    std::size_t operator()(const GlyphCacheKey& key) const
    {
        uint64_t value = key.font;
        value = value * 1315423911u + key.glyph_id;
        value = value * 1315423911u + key.pixel_size;
        value = value * 1315423911u + key.synthetic_style;
        value = value * 1315423911u + key.subpixel_phase;
        value = value * 1315423911u + static_cast<uint8_t>(key.mode);
        value = value * 1315423911u + key.sdf_fallback;
        return static_cast<std::size_t>(value);
    }
};

struct CachedGlyph {
    uint16_t page = 0;
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float bearing_x = 0.0f;
    float bearing_y = 0.0f;
    float sdf_px_range = 0.0f;
    uint32_t raster_pixel_size = 0;
};

struct AtlasPage {
    bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
};

class BgfxGlyphAtlas {
public:
    BgfxGlyphAtlas(text::TextEngine& engine, GlyphAtlasFormat format);
    ~BgfxGlyphAtlas();
    BgfxGlyphAtlas(const BgfxGlyphAtlas&) = delete;
    BgfxGlyphAtlas& operator=(const BgfxGlyphAtlas&) = delete;

    [[nodiscard]] const CachedGlyph* ensure(FontHandle font, uint32_t glyph_id,
                                            text::GlyphRasterRequest request);
    void begin_frame();
    void clear();
    [[nodiscard]] bgfx::TextureHandle texture(size_t page) const;
    [[nodiscard]] size_t slot_count() const { return m_pages.size(); }

private:
    bgfx::TextureHandle ensure_page(uint16_t page);
    void evict_page(uint16_t page);

    text::TextEngine& m_text;
    GlyphAtlasFormat m_format;
    text::GlyphAtlasPool m_atlas;
    std::vector<AtlasPage> m_pages;
    std::unordered_map<GlyphCacheKey, CachedGlyph, GlyphCacheKeyHash> m_glyphs;
    std::unordered_set<text::GlyphAtlasPool::Status> m_atlas_diagnostics;
};

} // namespace noveltea::bgfx_backend
