#include "render/bgfx/text/bgfx_glyph_atlas.hpp"

#include <cstdio>

namespace noveltea::bgfx_backend {

BgfxGlyphAtlas::BgfxGlyphAtlas(text::TextEngine& engine, GlyphAtlasFormat format)
    : m_text(engine), m_format(format), m_atlas(format == GlyphAtlasFormat::R8 ? 1u : 4u)
{
}

BgfxGlyphAtlas::~BgfxGlyphAtlas() { clear(); }

void BgfxGlyphAtlas::clear()
{
    for (auto& page : m_pages) {
        if (bgfx::isValid(page.texture))
            bgfx::destroy(page.texture);
    }
    m_pages.clear();
    m_glyphs.clear();
    m_atlas = text::GlyphAtlasPool(m_format == GlyphAtlasFormat::R8 ? 1u : 4u);
    m_atlas_diagnostics.clear();
}

bgfx::TextureHandle BgfxGlyphAtlas::texture(size_t page) const
{
    return page < m_pages.size() ? m_pages[page].texture
                                 : bgfx::TextureHandle{bgfx::kInvalidHandle};
}

bgfx::TextureHandle BgfxGlyphAtlas::ensure_page(uint16_t page_index)
{
    constexpr auto extent = text::GlyphAtlasPool::page_extent;
    if (m_pages.size() <= page_index)
        m_pages.resize(static_cast<size_t>(page_index) + 1u);
    auto& page = m_pages[page_index];
    if (!bgfx::isValid(page.texture)) {
        const bool r8 = m_format == GlyphAtlasFormat::R8;
        const auto format = r8 ? bgfx::TextureFormat::R8 : bgfx::TextureFormat::RGBA8;
        if (!bgfx::isTextureValid(0, false, 1, format, BGFX_TEXTURE_NONE))
            return BGFX_INVALID_HANDLE;
        std::vector<uint8_t> zeroes(static_cast<size_t>(extent) * extent * (r8 ? 1u : 4u), 0);
        page.texture = bgfx::createTexture2D(extent, extent, false, 1, format,
                                             BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, nullptr);
        if (bgfx::isValid(page.texture)) {
            bgfx::updateTexture2D(page.texture, 0, 0, 0, 0, extent, extent,
                                  bgfx::copy(zeroes.data(), static_cast<uint32_t>(zeroes.size())));
        }
    }
    return page.texture;
}

void BgfxGlyphAtlas::evict_page(uint16_t page)
{
    std::erase_if(m_glyphs, [page](const auto& entry) { return entry.second.page == page; });
    if (page < m_pages.size() && bgfx::isValid(m_pages[page].texture)) {
        bgfx::destroy(m_pages[page].texture);
        m_pages[page].texture = BGFX_INVALID_HANDLE;
    }
}

void BgfxGlyphAtlas::begin_frame()
{
    for (const auto page : m_atlas.begin_frame())
        evict_page(page);
}

const CachedGlyph* BgfxGlyphAtlas::ensure(FontHandle font, uint32_t glyph_id,
                                          text::GlyphRasterRequest request)
{
    const bool sdf = request.mode == text::GlyphRasterMode::Sdf;
    GlyphCacheKey key;
    key.font = font.id;
    key.glyph_id = glyph_id;
    key.pixel_size =
        sdf ? text::kSdfPixelSize : text::glyph_cache_pixel_size_key(request.pixel_size);
    key.synthetic_style = request.synthetic_style & (TextFontBold | TextFontItalic);
    key.subpixel_phase = sdf ? 0 : request.subpixel_phase;
    key.mode = request.mode;
    auto find = [&](const GlyphCacheKey& candidate) -> const CachedGlyph* {
        const auto found = m_glyphs.find(candidate);
        if (found == m_glyphs.end())
            return nullptr;
        m_atlas.pin(found->second.page);
        return &found->second;
    };
    if (const auto* found = find(key))
        return found;
    auto fallback_key = key;
    if (sdf) {
        fallback_key.pixel_size = text::glyph_cache_pixel_size_key(request.pixel_size);
        fallback_key.subpixel_phase = request.subpixel_phase;
        fallback_key.mode = text::GlyphRasterMode::Grayscale;
        fallback_key.sdf_fallback = true;
        if (const auto* found = find(fallback_key))
            return found;
    }
    auto bitmap = m_text.rasterize_glyph(font, glyph_id, request);
    if (!bitmap || bitmap->width == 0 || bitmap->height == 0) {
        return nullptr;
    }
    const bool distance_field = bitmap->sdf_px_range > 0.0f;
    if (sdf && !distance_field)
        key = fallback_key;
    const auto allocation = m_atlas.allocate(bitmap->width, bitmap->height,
                                             distance_field ? text::GlyphRasterMode::Sdf
                                                            : text::GlyphRasterMode::Grayscale);
    using Status = text::GlyphAtlasPool::Status;
    if (allocation.status != Status::Admitted &&
        m_atlas_diagnostics.insert(allocation.status).second) {
        const char* message = allocation.status == Status::Overflow ? "atlas soft budget exceeded"
                              : allocation.status == Status::Oversized
                                  ? "glyph exceeds atlas page"
                                  : "atlas hard budget exhausted";
        std::fprintf(stderr, "[text] %s\n", message);
    }
    if (!allocation.rect)
        return nullptr;
    const auto rect = *allocation.rect;
    if (allocation.recycled)
        evict_page(rect.page);
    bgfx::TextureHandle texture = ensure_page(rect.page);
    if (!bgfx::isValid(texture)) {
        return nullptr;
    }

    if (bitmap->width > 0 && bitmap->height > 0) {
        const auto upload = text::make_padded_glyph_upload(*bitmap, text::GlyphAtlasPool::padding,
                                                           m_format == GlyphAtlasFormat::R8
                                                               ? text::GlyphUploadFormat::R8
                                                               : text::GlyphUploadFormat::Rgba8);
        const auto& pixels = upload.pixels;
        bgfx::updateTexture2D(texture, 0, 0, static_cast<uint16_t>(rect.x - upload.glyph_x),
                              static_cast<uint16_t>(rect.y - upload.glyph_y), upload.width,
                              upload.height,
                              bgfx::copy(pixels.data(), static_cast<uint32_t>(pixels.size())));
    }

    CachedGlyph cached;
    cached.page = rect.page;
    constexpr float extent = text::GlyphAtlasPool::page_extent;
    cached.u0 = static_cast<float>(rect.x) / extent;
    cached.v0 = static_cast<float>(rect.y) / extent;
    cached.u1 = static_cast<float>(rect.x + rect.width) / extent;
    cached.v1 = static_cast<float>(rect.y + rect.height) / extent;
    cached.width = static_cast<float>(bitmap->width);
    cached.height = static_cast<float>(bitmap->height);
    cached.bearing_x = static_cast<float>(bitmap->bearing_x);
    cached.bearing_y = static_cast<float>(bitmap->bearing_y);
    cached.sdf_px_range = bitmap->sdf_px_range;
    cached.raster_pixel_size = bitmap->raster_pixel_size;
    auto inserted = m_glyphs.emplace(key, cached);
    return &inserted.first->second;
}

} // namespace noveltea::bgfx_backend
