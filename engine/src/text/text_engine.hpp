#pragma once

#include "noveltea/text/text.hpp"

#include <cstdint>
#include <cstddef>
#include <memory>
#include <optional>
#include <string_view>
#include <string>
#include <unordered_map>
#include <vector>

namespace noveltea::assets {
class AssetManager;
}

namespace noveltea::text {

struct FontAssetReadResult {
    std::vector<std::uint8_t> bytes;
    std::string error;
};

using FontAssetReader = FontAssetReadResult (*)(const void* context, std::string_view logical_path);

struct FontMetrics {
    float ascender = 0.0f;
    float descender = 0.0f;
    float line_gap = 0.0f;
    float line_height = 0.0f;
    float underline_position = 0.0f;
    float underline_thickness = 0.0f;
    float strike_position = 0.0f;
    float strike_thickness = 0.0f;
};

struct TextCoverageGap {
    std::uint32_t source_byte_begin = 0;
    std::uint32_t source_byte_end = 0;
    std::string text;
};

struct TextCoverageContext {
    std::string locale;
    std::string message_id;
    std::string source_path;
    std::vector<std::string> effective_font_stack;
};

struct TextCoverageDiagnostic {
    TextCoverageGap gap;
    TextCoverageContext context;
};

enum class GlyphRasterMode {
    Grayscale,
    Sdf
};

inline constexpr uint32_t kSdfPixelSize = 48;
inline constexpr uint32_t kSdfSpread = 8;
inline constexpr uint16_t kSdfGuardBand = 2;

struct GlyphRasterRequest {
    float pixel_size = 24.0f;
    uint32_t synthetic_style = TextFontRegular;
    GlyphRasterMode mode = GlyphRasterMode::Grayscale;
    uint8_t subpixel_phase = 0;
};

struct GlyphBitmap {
    uint32_t width = 0;
    uint32_t height = 0;
    int32_t bearing_x = 0;
    int32_t bearing_y = 0;
    Vec2 advance{};
    std::vector<uint8_t> coverage;
    float sdf_px_range = 0.0f;
    uint32_t raster_pixel_size = 0;
};

struct GlyphAtlasUpload {
    uint16_t width = 0;
    uint16_t height = 0;
    uint16_t glyph_x = 0;
    uint16_t glyph_y = 0;
    std::vector<uint8_t> pixels;
};

enum class GlyphUploadFormat {
    R8,
    Rgba8
};

struct FontFaceAccess {
    void* ft_face = nullptr;
    void* hb_font = nullptr;
};

struct FontFamilySourceBytes {
    std::vector<std::uint8_t> regular;
    std::optional<std::vector<std::uint8_t>> bold;
    std::optional<std::vector<std::uint8_t>> italic;
    std::optional<std::vector<std::uint8_t>> bold_italic;

    [[nodiscard]] std::uint64_t total_bytes() const noexcept;
};

class TextEngine {
public:
    TextEngine(FontAssetReader reader, const void* reader_context);
    explicit TextEngine(const assets::AssetManager& assets);
    ~TextEngine();

    TextEngine(const TextEngine&) = delete;
    TextEngine& operator=(const TextEngine&) = delete;

    [[nodiscard]] bool valid() const;
    [[nodiscard]] FontHandle load_font(const FontDesc& desc);
    [[nodiscard]] FontFamilyHandle register_font_family(const FontFamilyDesc& desc);
    [[nodiscard]] FontFamilyHandle register_private_font_family(FontFamilyDesc desc,
                                                                FontFamilySourceBytes sources);
    [[nodiscard]] bool unregister_font_family(FontFamilyHandle family);
    [[nodiscard]] FontFamilyHandle default_font_family() const;
    void set_default_font_family(FontFamilyHandle family);
    [[nodiscard]] ResolvedFont resolve_font(std::string_view alias, uint32_t style) const;
    [[nodiscard]] ResolvedFont resolve_font(FontFamilyHandle family, uint32_t style) const;
    [[nodiscard]] TextLayout layout_text(const Text& text) const;
    [[nodiscard]] TextLayout layout_text(const Text& text, float scale) const;
    [[nodiscard]] TextLayout layout_text(const StyledText& text) const;
    [[nodiscard]] TextLayout layout_text(const StyledText& text, float scale) const;
    [[nodiscard]] TextMetrics measure_text(const Text& text) const;
    [[nodiscard]] TextMetrics measure_text(FontHandle font, std::string_view value,
                                           float size) const;
    [[nodiscard]] std::vector<TextCoverageGap> unresolved_clusters(const StyledText& text) const;
    [[nodiscard]] std::vector<TextCoverageGap> unresolved_clusters(const StyledText& text,
                                                                   float scale) const;
    [[nodiscard]] std::vector<TextCoverageDiagnostic>
    coverage_diagnostics(const StyledText& text, TextCoverageContext context) const;
    [[nodiscard]] std::vector<TextCoverageDiagnostic>
    coverage_diagnostics(const StyledText& text, float scale, TextCoverageContext context) const;
    [[nodiscard]] std::optional<GlyphBitmap> rasterize_glyph(FontHandle font, uint32_t glyph_id,
                                                             float raster_pixel_size) const;
    [[nodiscard]] std::optional<GlyphBitmap> rasterize_glyph(FontHandle font, uint32_t glyph_id,
                                                             float raster_pixel_size,
                                                             uint32_t synthetic_style) const;
    [[nodiscard]] FontMetrics metrics(FontHandle font, float pixel_size) const;
    [[nodiscard]] std::optional<GlyphBitmap> rasterize_glyph(FontHandle font, uint32_t glyph_id,
                                                             GlyphRasterRequest request) const;
    [[nodiscard]] uint32_t glyph_index(FontHandle font, uint32_t codepoint) const;

private:
    [[nodiscard]] FontHandle load_font_from_bytes(const FontDesc& desc,
                                                  std::vector<std::uint8_t> bytes);
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

[[nodiscard]] uint32_t normalize_raster_pixel_size(float pixel_size);
[[nodiscard]] uint32_t glyph_cache_pixel_size_key(float pixel_size);
[[nodiscard]] uint8_t physical_subpixel_phase(float physical_x);
[[nodiscard]] GlyphRasterMode select_glyph_raster_mode(float physical_size, bool requires_sdf);
[[nodiscard]] std::optional<size_t> unibreak_marker_index_for_boundary(std::string_view value,
                                                                       size_t offset);
[[nodiscard]] bool is_utf8_boundary(std::string_view value, size_t offset);
[[nodiscard]] GlyphAtlasUpload make_padded_glyph_upload(const GlyphBitmap& bitmap, uint16_t padding,
                                                        GlyphUploadFormat format);

struct AtlasRect {
    uint16_t page = 0;
    uint16_t x = 0;
    uint16_t y = 0;
    uint16_t width = 0;
    uint16_t height = 0;
};

class ShelfAtlasPacker {
public:
    ShelfAtlasPacker(uint16_t width, uint16_t height, uint16_t padding);
    [[nodiscard]] AtlasRect add(uint16_t width, uint16_t height);
    [[nodiscard]] uint16_t width() const { return m_width; }
    [[nodiscard]] uint16_t height() const { return m_height; }
    [[nodiscard]] uint16_t page_count() const { return static_cast<uint16_t>(m_pages.size()); }

private:
    struct Page {
        uint16_t x = 0;
        uint16_t y = 0;
        uint16_t row_height = 0;
    };

    uint16_t m_width = 0;
    uint16_t m_height = 0;
    uint16_t m_padding = 0;
    std::vector<Page> m_pages;
};

// Pages are stable slots: a slot can be recycled only if no draw in this frame references it.
class GlyphAtlasPool {
public:
    static constexpr uint16_t page_extent = 1024;
    static constexpr uint16_t padding = 2;
    static constexpr size_t soft_budget = 8u * 1024u * 1024u;
    static constexpr size_t hard_budget = 16u * 1024u * 1024u;

    enum class Status {
        Admitted,
        Overflow,
        Oversized,
        Saturated
    };
    struct Allocation {
        Status status = Status::Saturated;
        std::optional<AtlasRect> rect;
        bool recycled = false;
    };

    explicit GlyphAtlasPool(size_t bytes_per_texel = 1);
    [[nodiscard]] Allocation allocate(uint32_t width, uint32_t height, GlyphRasterMode tier);
    void pin(uint16_t page);
    [[nodiscard]] std::vector<uint16_t> begin_frame();
    [[nodiscard]] size_t resident_bytes() const;

private:
    struct Page {
        GlyphRasterMode tier = GlyphRasterMode::Grayscale;
        uint16_t x = 0;
        uint16_t y = 0;
        uint16_t row_height = 0;
        uint64_t last_use = 0;
        bool resident = false;
        bool pinned = false;
    };
    [[nodiscard]] std::optional<AtlasRect> place(uint16_t index, uint16_t width, uint16_t height);
    [[nodiscard]] std::optional<uint16_t>
    eviction_candidate(std::optional<GlyphRasterMode> replacing) const;
    size_t m_page_bytes;
    uint64_t m_clock = 0;
    std::vector<Page> m_pages;
};

} // namespace noveltea::text
