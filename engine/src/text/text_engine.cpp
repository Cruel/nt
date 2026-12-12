#include "text/text_engine.hpp"

#include "text/text_breaks.hpp"

#include <SheenBidi/SBAlgorithm.h>
#include <SheenBidi/SBCodepointSequence.h>
#include <SheenBidi/SBLine.h>
#include <SheenBidi/SBParagraph.h>
#include <SheenBidi/SBRun.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_SYNTHESIS_H
#include FT_MODULE_H
#include FT_TRUETYPE_TABLES_H
#include <hb-ft.h>
#include <hb.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace noveltea::text {
namespace {

struct FtLibraryDeleter {
    void operator()(FT_Library library) const
    {
        if (library) {
            FT_Done_FreeType(library);
        }
    }
};

struct FtFaceDeleter {
    void operator()(FT_Face face) const
    {
        if (face) {
            FT_Done_Face(face);
        }
    }
};

struct HbFaceDeleter {
    void operator()(hb_face_t* face) const
    {
        if (face) {
            hb_face_destroy(face);
        }
    }
};

struct HbFontDeleter {
    void operator()(hb_font_t* font) const
    {
        if (font) {
            hb_font_destroy(font);
        }
    }
};

struct SbAlgorithmDeleter {
    void operator()(SBAlgorithmRef algorithm) const
    {
        if (algorithm) {
            SBAlgorithmRelease(algorithm);
        }
    }
};

struct SbParagraphDeleter {
    void operator()(SBParagraphRef paragraph) const
    {
        if (paragraph) {
            SBParagraphRelease(paragraph);
        }
    }
};

struct SbLineDeleter {
    void operator()(SBLineRef line) const
    {
        if (line) {
            SBLineRelease(line);
        }
    }
};

using FtLibraryPtr = std::unique_ptr<std::remove_pointer_t<FT_Library>, FtLibraryDeleter>;
using FtFacePtr = std::unique_ptr<std::remove_pointer_t<FT_Face>, FtFaceDeleter>;
using HbFacePtr = std::unique_ptr<hb_face_t, HbFaceDeleter>;
using HbFontPtr = std::unique_ptr<hb_font_t, HbFontDeleter>;
using SbAlgorithmPtr = std::unique_ptr<std::remove_pointer_t<SBAlgorithmRef>, SbAlgorithmDeleter>;
using SbParagraphPtr = std::unique_ptr<std::remove_pointer_t<SBParagraphRef>, SbParagraphDeleter>;
using SbLinePtr = std::unique_ptr<std::remove_pointer_t<SBLineRef>, SbLineDeleter>;

struct FontResource {
    FontDesc desc;
    std::vector<uint8_t> bytes;
    FtFacePtr ft_face;
    HbFacePtr hb_face;
    HbFontPtr hb_font;
};

struct ShapedGlyphData {
    uint32_t glyph_id = 0;
    uint32_t cluster = 0;
    Vec2 advance{};
    Vec2 offset{};
    FontHandle font{};
    uint32_t synthetic_style = TextFontRegular;
};

struct ShapedData {
    std::vector<ShapedGlyphData> glyphs;
    float width = 0.0f;
};

struct FontFamilyResource {
    std::string alias;
    FontHandle regular{};
    FontHandle bold{};
    FontHandle italic{};
    FontHandle bold_italic{};
    bool synthetic_styles = true;
};

uint32_t checked_u32(size_t value)
{
    return value > std::numeric_limits<uint32_t>::max() ? std::numeric_limits<uint32_t>::max()
                                                        : static_cast<uint32_t>(value);
}

std::string logical_font_path(const std::filesystem::path& path)
{
    const std::string requested = path.generic_string();
    return requested.find(":/") == std::string::npos ? "project:/" + requested : requested;
}

SBLevel base_level(TextDirection direction)
{
    switch (direction) {
    case TextDirection::LeftToRight:
        return 0;
    case TextDirection::RightToLeft:
        return 1;
    case TextDirection::Auto:
        return SBLevelDefaultLTR;
    }
    return SBLevelDefaultLTR;
}

hb_direction_t hb_direction(TextDirection direction)
{
    return direction == TextDirection::RightToLeft ? HB_DIRECTION_RTL : HB_DIRECTION_LTR;
}

TextDirection direction_from_level(SBLevel level)
{
    return (level & 1u) ? TextDirection::RightToLeft : TextDirection::LeftToRight;
}

FT_Int32 ft_load_flags(HintingMode hinting)
{
    FT_Int32 flags = FT_LOAD_DEFAULT;
    switch (hinting) {
    case HintingMode::None:
        flags |= FT_LOAD_NO_HINTING;
        break;
    case HintingMode::Light:
        flags |= FT_LOAD_TARGET_LIGHT;
        break;
    case HintingMode::Monochrome:
        flags |= FT_LOAD_TARGET_MONO;
        break;
    case HintingMode::Default:
        break;
    }
    return flags;
}

bool set_size(FontResource& font, float pixel_size)
{
    const auto pixels = static_cast<FT_UInt>(normalize_raster_pixel_size(pixel_size));
    if (FT_Set_Pixel_Sizes(font.ft_face.get(), 0, pixels) != 0) {
        return false;
    }
    hb_ft_font_changed(font.hb_font.get());
    return true;
}

FontMetrics metrics_for(FontResource& font, float pixel_size)
{
    FontMetrics result;
    if (!set_size(font, pixel_size) || !font.ft_face->size) {
        return result;
    }
    const FT_Size_Metrics& metrics = font.ft_face->size->metrics;
    result.ascender = static_cast<float>(metrics.ascender) / 64.0f;
    result.descender = static_cast<float>(metrics.descender) / 64.0f;
    result.line_height = static_cast<float>(metrics.height) / 64.0f;
    result.line_gap = result.line_height - (result.ascender - result.descender);
    const auto scale_y = [&](FT_Long value) {
        return static_cast<float>(FT_MulFix(value, metrics.y_scale)) / 64.0f;
    };
    result.underline_position = scale_y(font.ft_face->underline_position);
    result.underline_thickness = std::max(1.0f, scale_y(font.ft_face->underline_thickness));
    result.strike_position = result.ascender * 0.35f;
    result.strike_thickness = result.underline_thickness;
    result.cap_height = 0.7f * result.ascender;
    if (const auto* os2 =
            static_cast<const TT_OS2*>(FT_Get_Sfnt_Table(font.ft_face.get(), ft_sfnt_os2))) {
        if (os2->version >= 2 && os2->version != 0xffff && os2->sCapHeight > 0)
            result.cap_height = scale_y(os2->sCapHeight);
        result.strike_position = scale_y(os2->yStrikeoutPosition);
        result.strike_thickness = std::max(1.0f, scale_y(os2->yStrikeoutSize));
    }
    return result;
}

std::vector<uint32_t> cluster_ends(const std::vector<ShapedGlyphData>& glyphs, uint32_t run_end)
{
    std::vector<uint32_t> clusters;
    clusters.reserve(glyphs.size() + 1);
    for (const auto& glyph : glyphs) {
        clusters.push_back(glyph.cluster);
    }
    clusters.push_back(run_end);
    std::sort(clusters.begin(), clusters.end());
    clusters.erase(std::unique(clusters.begin(), clusters.end()), clusters.end());
    return clusters;
}

uint32_t source_end_for_cluster(uint32_t cluster, const std::vector<uint32_t>& sorted_clusters,
                                uint32_t run_end)
{
    auto it = std::upper_bound(sorted_clusters.begin(), sorted_clusters.end(), cluster);
    return it == sorted_clusters.end() ? run_end : *it;
}

[[nodiscard]] bool wants_bold(uint32_t style) noexcept { return (style & TextFontBold) != 0; }
[[nodiscard]] bool wants_italic(uint32_t style) noexcept { return (style & TextFontItalic) != 0; }

[[nodiscard]] uint32_t face_style_bits(uint32_t style) noexcept
{
    uint32_t bits = TextFontRegular;
    if (wants_bold(style)) {
        bits |= TextFontBold;
    }
    if (wants_italic(style)) {
        bits |= TextFontItalic;
    }
    return bits;
}

} // namespace

uint32_t normalize_raster_pixel_size(float pixel_size)
{
    if (!std::isfinite(pixel_size)) {
        return 1;
    }
    return static_cast<uint32_t>(std::max(1.0f, std::round(pixel_size)));
}

uint32_t glyph_cache_pixel_size_key(float pixel_size)
{
    return normalize_raster_pixel_size(pixel_size);
}

uint8_t physical_subpixel_phase(float physical_x)
{
    if (!std::isfinite(physical_x))
        return 0;
    // A tiny negative coordinate can round its fractional part up to 1.0f.
    // Keep the cache key in the four supported phases in that case as well.
    return static_cast<uint8_t>(
        std::min(3.0f, std::floor((physical_x - std::floor(physical_x)) * 4.0f)));
}

GlyphRasterMode select_glyph_raster_mode(float physical_size, bool requires_sdf)
{
    return requires_sdf || physical_size > 32.0f ? GlyphRasterMode::Sdf
                                                 : GlyphRasterMode::Grayscale;
}

bool is_utf8_boundary(std::string_view value, size_t offset)
{
    if (offset > value.size()) {
        return false;
    }
    if (offset == 0 || offset == value.size()) {
        return true;
    }
    return (static_cast<unsigned char>(value[offset]) & 0xC0u) != 0x80u;
}

std::optional<size_t> unibreak_marker_index_for_boundary(std::string_view value, size_t offset)
{
    if (offset == 0 || offset == value.size()) {
        return std::nullopt;
    }
    if (!is_utf8_boundary(value, offset)) {
        return std::nullopt;
    }
    return offset - 1u;
}

GlyphAtlasUpload make_padded_glyph_upload(const GlyphBitmap& bitmap, uint16_t padding)
{
    GlyphAtlasUpload upload;
    upload.width = static_cast<uint16_t>(bitmap.width + padding * 2u);
    upload.height = static_cast<uint16_t>(bitmap.height + padding * 2u);
    upload.glyph_x = padding;
    upload.glyph_y = padding;
    upload.pixels.assign(static_cast<size_t>(upload.width) * upload.height, 0);
    for (uint32_t y = 0; y < bitmap.height; ++y) {
        std::copy_n(bitmap.coverage.begin() + static_cast<size_t>(y) * bitmap.width, bitmap.width,
                    upload.pixels.begin() + static_cast<size_t>(y + padding) * upload.width +
                        padding);
    }
    return upload;
}

struct TextEngine::Impl {
    Impl(FontAssetReader configured_reader, const void* configured_reader_context)
        : reader(configured_reader), reader_context(configured_reader_context)
    {
        FT_Library raw = nullptr;
        if (FT_Init_FreeType(&raw) == 0) {
            library.reset(raw);
        }
    }

    FontAssetReader reader = nullptr;
    const void* reader_context = nullptr;
    FtLibraryPtr library;
    mutable std::unordered_map<uint32_t, FontResource> fonts;
    std::unordered_map<uint32_t, FontFamilyResource> families;
    std::unordered_map<std::string, uint32_t> families_by_alias;
    mutable std::unordered_set<std::string> diagnostics;
    uint32_t default_family_id = 0;
    uint32_t system_family_id = 0;
    uint32_t next_id = 1;
    uint32_t next_family_id = 1;

    FontResource* find(FontHandle handle) const
    {
        auto it = fonts.find(handle.id);
        return it == fonts.end() ? nullptr : &it->second;
    }

    const FontFamilyResource* find_family(FontFamilyHandle handle) const
    {
        auto it = families.find(handle.id);
        return it == families.end() ? nullptr : &it->second;
    }

    const FontFamilyResource* find_family(std::string_view alias) const
    {
        const auto it = families_by_alias.find(std::string(alias));
        return it == families_by_alias.end() ? nullptr : find_family(FontFamilyHandle{it->second});
    }

    void diagnose_once(const std::string& key, const std::string& message) const
    {
        if (diagnostics.insert(key).second) {
            std::fprintf(stderr, "[text] %s\n", message.c_str());
        }
    }

    ShapedData shape(const Text& text, uint32_t begin, uint32_t end, TextDirection direction,
                     float physical_size, float inverse_scale) const
    {
        ShapedData shaped;
        FontResource* font = find(text.font);
        if (!font || begin >= end || end > text.value.size() || !set_size(*font, physical_size)) {
            return shaped;
        }

        hb_buffer_t* buffer = hb_buffer_create();
        hb_buffer_add_utf8(buffer, text.value.data(), static_cast<int>(text.value.size()),
                           static_cast<unsigned>(begin), static_cast<int>(end - begin));
        hb_buffer_set_direction(buffer, hb_direction(direction));
        hb_buffer_set_language(
            buffer,
            hb_language_from_string(text.language.c_str(), static_cast<int>(text.language.size())));
        hb_buffer_guess_segment_properties(buffer);
        std::vector<hb_feature_t> features;
        features.reserve(text.style.open_type_features.size());
        for (const auto& feature : text.style.open_type_features) {
            if (feature.tag.size() == 4) {
                features.push_back({hb_tag_from_string(feature.tag.data(), 4), feature.value,
                                    HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END});
            }
        }
        hb_shape(font->hb_font.get(), buffer, features.data(),
                 static_cast<unsigned>(features.size()));

        unsigned glyph_count = 0;
        const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, &glyph_count);
        const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer, &glyph_count);
        shaped.glyphs.reserve(glyph_count);
        for (unsigned i = 0; i < glyph_count; ++i) {
            ShapedGlyphData glyph;
            glyph.glyph_id = infos[i].codepoint;
            glyph.cluster = infos[i].cluster;
            glyph.advance = {static_cast<float>(positions[i].x_advance) / 64.0f * inverse_scale,
                             -static_cast<float>(positions[i].y_advance) / 64.0f * inverse_scale};
            glyph.offset = {static_cast<float>(positions[i].x_offset) / 64.0f * inverse_scale,
                            -static_cast<float>(positions[i].y_offset) / 64.0f * inverse_scale};
            // Tracking applies once per shaping cluster, never between a base
            // character and its combining marks or components of a ligature.
            if (i + 1 == glyph_count || infos[i + 1].cluster != infos[i].cluster)
                glyph.advance.x += text.style.letter_spacing;
            shaped.width += glyph.advance.x;
            shaped.glyphs.push_back(glyph);
        }
        hb_buffer_destroy(buffer);
        return shaped;
    }

    float range_width(const Text& text, uint32_t begin, uint32_t end, TextDirection direction,
                      float physical_size, float inverse_scale) const
    {
        return shape(text, begin, end, direction, physical_size, inverse_scale).width;
    }
};

TextEngine::TextEngine(FontAssetReader reader, const void* reader_context)
    : m_impl(std::make_unique<Impl>(reader, reader_context))
{
}

TextEngine::~TextEngine() = default;

bool TextEngine::valid() const { return m_impl && m_impl->library; }

std::uint64_t FontFamilySourceBytes::total_bytes() const noexcept
{
    std::uint64_t total = regular.size();
    const auto add = [&total](const auto& value) {
        if (!value)
            return;
        const auto size = static_cast<std::uint64_t>(value->size());
        total = size > std::numeric_limits<std::uint64_t>::max() - total
                    ? std::numeric_limits<std::uint64_t>::max()
                    : total + size;
    };
    add(bold);
    add(italic);
    add(bold_italic);
    return total;
}

FontHandle TextEngine::load_font(const FontDesc& desc)
{
    if (!valid()) {
        return {};
    }

    const std::string logical_path = logical_font_path(desc.asset_path);
    if (!m_impl->reader) {
        std::fprintf(stderr, "[text] failed to load font: %s (no font asset reader)\n",
                     logical_path.c_str());
        return {};
    }
    auto bytes = m_impl->reader(m_impl->reader_context, logical_path);
    if (bytes.bytes.empty()) {
        std::fprintf(stderr, "[text] failed to load font: %s (%s)\n", logical_path.c_str(),
                     bytes.error.c_str());
        return {};
    }

    return load_font_from_bytes(desc, std::move(bytes.bytes));
}

FontHandle TextEngine::load_font_from_bytes(const FontDesc& desc, std::vector<std::uint8_t> bytes)
{
    if (!valid() || bytes.empty())
        return {};

    const std::string logical_path = logical_font_path(desc.asset_path);
    FontResource font;
    font.desc = desc;
    font.bytes = std::move(bytes);

    FT_Face raw_face = nullptr;
    const FT_Error face_error = FT_New_Memory_Face(
        m_impl->library.get(), font.bytes.data(), static_cast<FT_Long>(font.bytes.size()),
        static_cast<FT_Long>(desc.face_index), &raw_face);
    if (face_error != 0 || !raw_face) {
        std::fprintf(stderr, "[text] FreeType failed to create face: %s\n", logical_path.c_str());
        return {};
    }
    font.ft_face.reset(raw_face);
    font.hb_face.reset(hb_ft_face_create_referenced(font.ft_face.get()));
    font.hb_font.reset(hb_ft_font_create_referenced(font.ft_face.get()));
    if (!font.hb_face || !font.hb_font) {
        return {};
    }

    const uint32_t id = m_impl->next_id++;
    m_impl->fonts.emplace(id, std::move(font));
    return FontHandle{id};
}

FontFamilyHandle TextEngine::register_private_font_family(FontFamilyDesc desc,
                                                          FontFamilySourceBytes sources)
{
    FontFamilyResource family;
    family.alias = desc.alias.empty() ? "private" : std::move(desc.alias);
    family.synthetic_styles = desc.synthetic_styles;
    family.regular = load_font_from_bytes(desc.regular, std::move(sources.regular));
    if (!family.regular)
        return {};

    const auto load_optional = [&](const std::optional<FontDesc>& face,
                                   std::optional<std::vector<std::uint8_t>>& bytes) -> FontHandle {
        if (!face || !bytes)
            return {};
        return load_font_from_bytes(*face, std::move(*bytes));
    };
    family.bold = load_optional(desc.bold, sources.bold);
    family.italic = load_optional(desc.italic, sources.italic);
    family.bold_italic = load_optional(desc.bold_italic, sources.bold_italic);

    const uint32_t id = m_impl->next_family_id++;
    const auto [stored_it, inserted] = m_impl->families.emplace(id, std::move(family));
    if (!inserted)
        return {};
    // Asset residency may prepare another copy of the system face. Its
    // lease owns only that copy, not the renderer's permanent fallback.
    // Focused Stage Text deliberately relies on the permanent sys alias.
    if (stored_it->second.alias != kSystemFontAlias || m_impl->system_family_id == 0)
        m_impl->families_by_alias[stored_it->second.alias] = id;
    return FontFamilyHandle{id};
}

bool TextEngine::unregister_font_family(FontFamilyHandle family)
{
    if (!m_impl)
        return false;
    const auto found = m_impl->families.find(family.id);
    if (found == m_impl->families.end())
        return false;

    const FontFamilyResource resource = found->second;
    for (auto it = m_impl->families_by_alias.begin(); it != m_impl->families_by_alias.end();) {
        if (it->second == family.id)
            it = m_impl->families_by_alias.erase(it);
        else
            ++it;
    }
    const std::array handles{resource.regular, resource.bold, resource.italic,
                             resource.bold_italic};
    for (const auto handle : handles) {
        if (handle)
            m_impl->fonts.erase(handle.id);
    }
    if (m_impl->system_family_id == family.id)
        m_impl->system_family_id = 0;
    if (m_impl->default_family_id == family.id) {
        m_impl->default_family_id = m_impl->system_family_id;
        if (m_impl->default_family_id != 0)
            m_impl->families_by_alias[""] = m_impl->default_family_id;
    }
    m_impl->families.erase(found);
    return true;
}

FontFamilyHandle TextEngine::register_font_family(const FontFamilyDesc& desc)
{
    FontFamilyResource family;
    family.alias = desc.alias.empty() ? "default" : desc.alias;
    family.synthetic_styles = desc.synthetic_styles;
    family.regular = load_font(desc.regular);
    if (!family.regular) {
        if (!desc.alias.empty()) {
            m_impl->diagnose_once("family-regular:" + desc.alias,
                                  "font family '" + desc.alias +
                                      "' has no usable regular/base face");
        }
        return {};
    }

    const auto load_optional = [&](const std::optional<FontDesc>& face,
                                   std::string_view style_name) -> FontHandle {
        if (!face) {
            return {};
        }
        FontHandle handle = load_font(*face);
        if (!handle) {
            m_impl->diagnose_once("family-optional:" + family.alias + ":" + std::string(style_name),
                                  "font family '" + family.alias + "' failed to load " +
                                      std::string(style_name) +
                                      " face; synthetic fallback may be used");
        }
        return handle;
    };
    family.bold = load_optional(desc.bold, "bold");
    family.italic = load_optional(desc.italic, "italic");
    family.bold_italic = load_optional(desc.bold_italic, "bold-italic");

    const uint32_t id = m_impl->next_family_id++;
    const auto [stored_it, inserted] = m_impl->families.emplace(id, std::move(family));
    if (!inserted)
        return {};
    const auto& stored = stored_it->second;
    m_impl->families_by_alias[stored.alias] = id;
    if (stored.alias == kSystemFontAlias) {
        m_impl->system_family_id = id;
        m_impl->families_by_alias[std::string(kSystemFontDisplayName)] = id;
        m_impl->families_by_alias["runtime-ui"] = id;
    }
    if (m_impl->default_family_id == 0) {
        m_impl->default_family_id = id;
        m_impl->families_by_alias[""] = id;
    }
    return FontFamilyHandle{id};
}

FontFamilyHandle TextEngine::default_font_family() const
{
    return FontFamilyHandle{m_impl ? m_impl->default_family_id : 0u};
}

void TextEngine::set_default_font_family(FontFamilyHandle family)
{
    if (!m_impl || !m_impl->find_family(family)) {
        return;
    }
    m_impl->default_family_id = family.id;
    m_impl->families_by_alias[""] = family.id;
}

ResolvedFont TextEngine::resolve_font(std::string_view alias, uint32_t style) const
{
    ResolvedFont resolved;
    resolved.requested_style = style;
    if (!m_impl) {
        return resolved;
    }

    const FontFamilyResource* family = alias.empty() ? nullptr : m_impl->find_family(alias);
    if (!family && alias.empty() && m_impl->default_family_id != 0) {
        family = m_impl->find_family(FontFamilyHandle{m_impl->default_family_id});
    }
    if (!family && !alias.empty()) {
        m_impl->diagnose_once("unknown-family:" + std::string(alias),
                              "unknown font family '" + std::string(alias) +
                                  "'; falling back to default font family");
        family = m_impl->find_family(FontFamilyHandle{m_impl->default_family_id});
    }
    if (!family) {
        return resolved;
    }

    std::uint32_t family_id = 0;
    for (const auto& [id, candidate] : m_impl->families) {
        if (&candidate == family) {
            family_id = id;
            break;
        }
    }
    return resolve_font(FontFamilyHandle{family_id}, style);
}

ResolvedFont TextEngine::resolve_font(FontFamilyHandle family_handle, uint32_t style) const
{
    ResolvedFont resolved;
    resolved.requested_style = style;
    if (!m_impl)
        return resolved;
    const FontFamilyResource* family = m_impl->find_family(family_handle);
    if (!family)
        return resolved;

    resolved.alias = family->alias;
    const uint32_t requested_face_style = face_style_bits(style);
    FontHandle face = family->regular;
    uint32_t real_style = TextFontRegular;
    if (requested_face_style == (TextFontBold | TextFontItalic) && family->bold_italic) {
        face = family->bold_italic;
        real_style = TextFontBold | TextFontItalic;
    } else if (requested_face_style == TextFontBold && family->bold) {
        face = family->bold;
        real_style = TextFontBold;
    } else if (requested_face_style == TextFontItalic && family->italic) {
        face = family->italic;
        real_style = TextFontItalic;
    } else if (requested_face_style == (TextFontBold | TextFontItalic)) {
        if (family->italic) {
            face = family->italic;
            real_style = TextFontItalic;
        } else if (family->bold) {
            face = family->bold;
            real_style = TextFontBold;
        }
    }

    uint32_t missing_style = requested_face_style & ~real_style;
    if (!family->synthetic_styles && missing_style != 0) {
        m_impl->diagnose_once("missing-style:" + family->alias + ":" + std::to_string(style),
                              "font family '" + family->alias +
                                  "' has no requested styled face and synthetic styles are "
                                  "disabled; using regular face");
        face = family->regular;
        missing_style = TextFontRegular;
    }

    resolved.face = face;
    resolved.synthetic_style = missing_style;
    return resolved;
}

TextMetrics TextEngine::measure_text(FontHandle font, std::string_view value, float size) const
{
    Text text;
    text.font = font;
    text.value = std::string(value);
    text.style.size = size;
    text.wrap = TextWrap::NoWrap;
    return measure_text(text);
}

TextMetrics TextEngine::measure_text(const Text& text) const { return layout_text(text).metrics; }

TextLayout TextEngine::layout_text(const Text& text) const { return layout_text(text, 1.0f); }

TextLayout TextEngine::layout_text(const Text& text, float scale) const
{
    TextLayout layout;
    layout.bounds = text.bounds;
    layout.style = text.style;
    layout.align = text.align;
    layout.transform = text.transform;
    FontResource* font = m_impl->find(text.font);
    if (!font || text.value.empty()) {
        return layout;
    }

    const float effective_scale = std::isfinite(scale) && scale > 0.0f ? scale : 1.0f;
    const float physical_size =
        static_cast<float>(normalize_raster_pixel_size(text.style.size * effective_scale));
    const float inverse_scale =
        text.style.size > 0.0f ? text.style.size / physical_size : 1.0f / effective_scale;
    const FontMetrics physical_font_metrics = metrics_for(*font, physical_size);
    const FontMetrics font_metrics{
        physical_font_metrics.ascender * inverse_scale,
        physical_font_metrics.descender * inverse_scale,
        physical_font_metrics.line_gap * inverse_scale,
        physical_font_metrics.line_height * inverse_scale,
    };
    const float line_height = text.style.line_height > 0.0f
                                  ? std::max(text.style.size * text.style.line_height, 1.0f)
                                  : std::max(font_metrics.line_height, text.style.size);
    const TextBreaks breaks = collect_text_breaks(text.value, text.language);
    const SBCodepointSequence sequence{SBStringEncodingUTF8, text.value.data(), text.value.size()};
    SbAlgorithmPtr algorithm(SBAlgorithmCreate(&sequence));
    if (!algorithm) {
        return layout;
    }
    SbParagraphPtr paragraph(SBAlgorithmCreateParagraph(algorithm.get(), 0, text.value.size(),
                                                        base_level(text.direction)));
    if (!paragraph) {
        return layout;
    }

    const TextDirection paragraph_direction =
        direction_from_level(SBParagraphGetBaseLevel(paragraph.get()));
    layout.direction = paragraph_direction;
    const float wrap_width =
        text.wrap != TextWrap::NoWrap && text.bounds.width > 0.0f ? text.bounds.width : 0.0f;
    const auto all_shaped = m_impl->shape(text, 0, checked_u32(text.value.size()),
                                          paragraph_direction, physical_size, inverse_scale);
    std::set<uint32_t> cluster_boundaries;
    cluster_boundaries.insert(0);
    cluster_boundaries.insert(checked_u32(text.value.size()));
    for (const auto& glyph : all_shaped.glyphs) {
        cluster_boundaries.insert(glyph.cluster);
    }

    uint32_t line_begin = 0;
    while (line_begin < text.value.size()) {
        uint32_t mandatory_end = checked_u32(text.value.size());
        for (uint32_t i = line_begin; i < text.value.size(); ++i) {
            if (text.value[i] == '\n') {
                mandatory_end = i;
                break;
            }
        }

        uint32_t line_end = mandatory_end;
        if (wrap_width > 0.0f) {
            float best_width = 0.0f;
            uint32_t best = line_begin;
            for (uint32_t candidate = line_begin + 1; candidate <= mandatory_end; ++candidate) {
                if (candidate < mandatory_end &&
                    !(text.wrap == TextWrap::Character
                          ? text_valid_boundary(text.value, breaks, candidate, cluster_boundaries)
                          : text_legal_line_break_boundary(text.value, breaks, candidate,
                                                           cluster_boundaries))) {
                    continue;
                }
                const float width = m_impl->range_width(
                    text, line_begin, candidate, paragraph_direction, physical_size, inverse_scale);
                if (width <= wrap_width || best == line_begin) {
                    best = candidate;
                    best_width = width;
                }
                if (width > wrap_width && best != candidate) {
                    break;
                }
            }
            line_end = best > line_begin ? best : mandatory_end;
            if (best_width <= 0.0f && line_end > line_begin) {
                best_width = m_impl->range_width(text, line_begin, line_end, paragraph_direction,
                                                 physical_size, inverse_scale);
            }
            (void)best_width;
        }

        SbLinePtr bidi_line(
            SBParagraphCreateLine(paragraph.get(), line_begin, line_end - line_begin));
        TextLine line;
        line.source_byte_begin = line_begin;
        line.source_byte_end = line_end;
        line.baseline = text.bounds.y + font_metrics.ascender +
                        static_cast<float>(layout.lines.size()) * line_height;

        if (bidi_line) {
            const SBRun* runs = SBLineGetRunsPtr(bidi_line.get());
            const SBUInteger run_count = SBLineGetRunCount(bidi_line.get());
            for (SBUInteger run_index = 0; run_index < run_count; ++run_index) {
                const SBRun& run = runs[run_index];
                const uint32_t run_begin = checked_u32(run.offset);
                const uint32_t run_end = checked_u32(run.offset + run.length);
                const TextDirection run_direction = direction_from_level(run.level);
                auto shaped = m_impl->shape(text, run_begin, run_end, run_direction, physical_size,
                                            inverse_scale);
                auto sorted_clusters = cluster_ends(shaped.glyphs, run_end);
                ShapedRun visual_run;
                visual_run.source_byte_begin = run_begin;
                visual_run.source_byte_end = run_end;
                visual_run.direction = run_direction;
                visual_run.bidi_level = run.level;
                visual_run.glyphs.reserve(shaped.glyphs.size());
                float pen_x = text.bounds.x + line.width;
                for (const auto& glyph : shaped.glyphs) {
                    PositionedGlyph positioned;
                    positioned.glyph_id = glyph.glyph_id;
                    positioned.source_byte_begin = glyph.cluster;
                    positioned.source_byte_end =
                        source_end_for_cluster(glyph.cluster, sorted_clusters, run_end);
                    positioned.position = {pen_x, line.baseline};
                    positioned.advance = glyph.advance;
                    positioned.offset = glyph.offset;
                    positioned.font = text.font;
                    positioned.synthetic_font_style = TextFontRegular;
                    positioned.logical_pixel_size = text.style.size;
                    positioned.raster_pixel_size = physical_size;
                    visual_run.glyphs.push_back(positioned);
                    pen_x += glyph.advance.x;
                }
                line.width += shaped.width;
                line.visual_runs.push_back(std::move(visual_run));
            }
        }

        float align_offset = 0.0f;
        const bool final_line = line_end >= text.value.size();
        const float box_width = text.bounds.width > 0.0f ? text.bounds.width : line.width;
        const TextAlign effective_align = text.align;
        if (box_width > line.width) {
            if (effective_align == TextAlign::Center) {
                align_offset = (box_width - line.width) * 0.5f;
            } else if ((effective_align == TextAlign::End &&
                        paragraph_direction == TextDirection::LeftToRight) ||
                       (effective_align == TextAlign::Start &&
                        paragraph_direction == TextDirection::RightToLeft)) {
                align_offset = box_width - line.width;
            } else if (effective_align == TextAlign::Justify && !final_line) {
                uint32_t spaces = 0;
                for (uint32_t i = line.source_byte_begin; i < line.source_byte_end; ++i) {
                    if (text.value[i] == ' ') {
                        ++spaces;
                    }
                }
                if (spaces > 0) {
                    const float extra = (box_width - line.width) / static_cast<float>(spaces);
                    float accumulated = 0.0f;
                    for (auto& run : line.visual_runs) {
                        for (auto& glyph : run.glyphs) {
                            glyph.position.x += accumulated;
                            if (glyph.source_byte_begin < text.value.size() &&
                                text.value[glyph.source_byte_begin] == ' ') {
                                glyph.advance.x += extra;
                                accumulated += extra;
                            }
                        }
                    }
                    line.width = box_width;
                }
            }
        }
        if (align_offset != 0.0f) {
            for (auto& run : line.visual_runs) {
                for (auto& glyph : run.glyphs) {
                    glyph.position.x += align_offset;
                }
            }
        }

        layout.metrics.width = std::max(layout.metrics.width, line.width + align_offset);
        layout.lines.push_back(std::move(line));

        if (mandatory_end < text.value.size() && line_end == mandatory_end) {
            line_begin = mandatory_end + 1;
        } else {
            line_begin = line_end;
        }
    }

    layout.metrics.line_count = checked_u32(layout.lines.size());
    layout.metrics.line_height = line_height;
    layout.metrics.height = line_height * static_cast<float>(layout.lines.size());
    if (text.bounds.height > 0.0f && layout.metrics.height > text.bounds.height) {
        layout.overflowed = true;
        const uint32_t visible_lines =
            static_cast<uint32_t>(std::floor(text.bounds.height / line_height));
        if (visible_lines < layout.lines.size()) {
            layout.lines.resize(visible_lines);
            layout.metrics.line_count = checked_u32(layout.lines.size());
            layout.metrics.height = line_height * static_cast<float>(layout.lines.size());
        }
    }
    return layout;
}

TextLayout TextEngine::layout_text(const StyledText& styled_text) const
{
    return layout_text(styled_text, 1.0f);
}

TextLayout TextEngine::layout_text(const StyledText& styled_text, float scale) const
{
    TextLayout layout;
    layout.bounds = styled_text.bounds;
    layout.align = styled_text.align;
    layout.transform = styled_text.transform;
    if (styled_text.value.empty()) {
        return layout;
    }

    struct ResolvedSpan {
        TextSpan span;
        std::vector<ResolvedFont> fonts;
        float physical_size = 0.0f;
        float inverse_scale = 1.0f;
        FontMetrics metrics{};
    };

    const auto byte_size = checked_u32(styled_text.value.size());
    const auto is_continuation_byte = [&](uint32_t offset) {
        return offset < styled_text.value.size() &&
               (static_cast<unsigned char>(styled_text.value[offset]) & 0xC0u) == 0x80u;
    };
    const auto snap_begin = [&](uint32_t offset) {
        offset = std::min(offset, byte_size);
        while (offset > 0 && is_continuation_byte(offset)) {
            --offset;
        }
        return offset;
    };
    const auto snap_end = [&](uint32_t offset) {
        offset = std::min(offset, byte_size);
        while (offset < byte_size && is_continuation_byte(offset)) {
            ++offset;
        }
        return offset;
    };

    auto raw_spans = styled_text.spans;
    if (raw_spans.empty()) {
        TextSpan span;
        span.source_byte_begin = 0;
        span.source_byte_end = byte_size;
        raw_spans.push_back(std::move(span));
    }
    std::stable_sort(raw_spans.begin(), raw_spans.end(),
                     [](const TextSpan& lhs, const TextSpan& rhs) {
                         return lhs.source_byte_begin < rhs.source_byte_begin;
                     });

    std::vector<TextSpan> spans;
    spans.reserve(raw_spans.size() + 1);
    uint32_t cursor = 0;
    const auto append_default_gap = [&](std::vector<TextSpan>& out, uint32_t begin, uint32_t end) {
        if (begin >= end) {
            return;
        }
        TextSpan gap;
        gap.source_byte_begin = begin;
        gap.source_byte_end = end;
        out.push_back(std::move(gap));
    };
    for (auto span : raw_spans) {
        uint32_t begin = snap_begin(span.source_byte_begin);
        uint32_t end = snap_end(span.source_byte_end);
        if (end <= begin || end <= cursor) {
            continue;
        }
        if (begin < cursor) {
            begin = cursor;
        }
        if (cursor < begin) {
            append_default_gap(spans, cursor, begin);
        }
        span.source_byte_begin = begin;
        span.source_byte_end = end;
        spans.push_back(std::move(span));
        cursor = end;
    }
    if (cursor < byte_size) {
        append_default_gap(spans, cursor, byte_size);
    }

    std::vector<ResolvedSpan> resolved_spans;
    resolved_spans.reserve(spans.size());
    for (const auto& span : spans) {
        ResolvedSpan out;
        out.span = span;
        out.physical_size = static_cast<float>(normalize_raster_pixel_size(span.size * scale));
        out.inverse_scale = span.size / std::max(out.physical_size, 1.0f);

        const auto append_font = [&](ResolvedFont resolved) {
            if (!resolved.face)
                return;
            if (std::find_if(out.fonts.begin(), out.fonts.end(), [&](const ResolvedFont& current) {
                    return current.face == resolved.face &&
                           current.synthetic_style == resolved.synthetic_style;
                }) == out.fonts.end())
                out.fonts.push_back(std::move(resolved));
        };
        append_font(resolve_font(span.font_alias, span.font_style));
        for (const auto& alias : styled_text.fallback_font_aliases) {
            if (const auto* family = m_impl->find_family(alias)) {
                for (const auto& [id, candidate] : m_impl->families) {
                    if (&candidate == family) {
                        append_font(resolve_font(FontFamilyHandle{id}, span.font_style));
                        break;
                    }
                }
            }
        }
        if (const auto* system = m_impl->find_family(kSystemFontAlias)) {
            for (const auto& [id, candidate] : m_impl->families) {
                if (&candidate == system) {
                    append_font(resolve_font(FontFamilyHandle{id}, span.font_style));
                    break;
                }
            }
        }
        if (out.fonts.empty())
            continue;
        if (auto* font = m_impl->find(out.fonts.front().face))
            out.metrics = metrics_for(*font, out.physical_size);
        out.metrics.ascender *= out.inverse_scale;
        out.metrics.descender *= out.inverse_scale;
        out.metrics.cap_height *= out.inverse_scale;
        out.metrics.line_height *= out.inverse_scale;
        if (out.metrics.line_height <= 0.0f) {
            out.metrics.line_height = std::max(span.size, 1.0f);
            out.metrics.ascender = out.metrics.line_height;
        }
        if (span.line_height > 0.0f)
            out.metrics.line_height = std::max(span.size * span.line_height, 1.0f);
        resolved_spans.push_back(std::move(out));
    }
    if (resolved_spans.empty()) {
        return layout;
    }

    const auto spans_intersecting = [&](uint32_t begin, uint32_t end) {
        std::vector<const ResolvedSpan*> result;
        for (const auto& span : resolved_spans) {
            if (span.span.source_byte_end <= begin || span.span.source_byte_begin >= end) {
                continue;
            }
            result.push_back(&span);
        }
        return result;
    };
    const auto shape_with_font = [&](const ResolvedSpan& span, const ResolvedFont& font,
                                     uint32_t begin, uint32_t end, TextDirection direction) {
        Text text;
        text.value = styled_text.value;
        text.font = font.face;
        text.style.size = span.span.size;
        text.style.letter_spacing = span.span.letter_spacing;
        text.style.open_type_features = span.span.open_type_features;
        text.style.line_height = span.span.line_height;
        text.language = styled_text.language;
        auto shaped =
            m_impl->shape(text, begin, end, direction, span.physical_size, span.inverse_scale);
        for (auto& glyph : shaped.glyphs) {
            glyph.font = font.face;
            glyph.synthetic_style = font.synthetic_style;
        }
        return shaped;
    };
    const auto shape_span_range = [&](const ResolvedSpan& span, uint32_t begin, uint32_t end,
                                      TextDirection direction) {
        if (const auto& icon = span.span.icon) {
            float top = -icon->size.y;
            if (icon->align == TextIconAlign::Bottom)
                top -= span.metrics.descender;
            else if (icon->align == TextIconAlign::Center)
                top = -0.5f * (span.metrics.cap_height + icon->size.y);
            return ShapedData{{ShapedGlyphData{.cluster = begin,
                                               .advance = {icon->size.x, 0},
                                               .offset = {0, top},
                                               .font = span.fonts.front().face}},
                              icon->size.x};
        }
        auto shaped = shape_with_font(span, span.fonts.front(), begin, end, direction);
        if (span.fonts.size() <= 1 || shaped.glyphs.empty() ||
            std::none_of(shaped.glyphs.begin(), shaped.glyphs.end(),
                         [](const ShapedGlyphData& glyph) { return glyph.glyph_id == 0; }))
            return shaped;

        const auto sorted_clusters = cluster_ends(shaped.glyphs, end);
        ShapedData resolved;
        for (std::size_t index = 0; index < shaped.glyphs.size();) {
            const auto cluster = shaped.glyphs[index].cluster;
            std::size_t group_end = index + 1;
            bool missing = shaped.glyphs[index].glyph_id == 0;
            while (group_end < shaped.glyphs.size() &&
                   shaped.glyphs[group_end].cluster == cluster) {
                missing = missing || shaped.glyphs[group_end].glyph_id == 0;
                ++group_end;
            }

            bool replaced = false;
            if (missing) {
                const auto cluster_end = source_end_for_cluster(cluster, sorted_clusters, end);
                for (std::size_t fallback = 1; fallback < span.fonts.size(); ++fallback) {
                    auto candidate = shape_with_font(span, span.fonts[fallback], cluster,
                                                     cluster_end, direction);
                    if (!candidate.glyphs.empty() &&
                        std::none_of(
                            candidate.glyphs.begin(), candidate.glyphs.end(),
                            [](const ShapedGlyphData& glyph) { return glyph.glyph_id == 0; })) {
                        resolved.width += candidate.width;
                        resolved.glyphs.insert(resolved.glyphs.end(), candidate.glyphs.begin(),
                                               candidate.glyphs.end());
                        replaced = true;
                        break;
                    }
                }
            }
            if (!replaced) {
                for (std::size_t glyph = index; glyph < group_end; ++glyph) {
                    resolved.width += shaped.glyphs[glyph].advance.x;
                    resolved.glyphs.push_back(shaped.glyphs[glyph]);
                }
            }
            index = group_end;
        }
        return resolved;
    };
    const auto range_width = [&](uint32_t begin, uint32_t end, TextDirection direction) {
        float width = 0.0f;
        for (const auto* span : spans_intersecting(begin, end)) {
            const uint32_t segment_begin = std::max(begin, span->span.source_byte_begin);
            const uint32_t segment_end = std::min(end, span->span.source_byte_end);
            if (segment_begin < segment_end) {
                width += shape_span_range(*span, segment_begin, segment_end, direction).width;
            }
        }
        return width;
    };

    const TextBreaks breaks = collect_text_breaks(styled_text.value, styled_text.language);
    const SBCodepointSequence sequence{SBStringEncodingUTF8, styled_text.value.data(),
                                       styled_text.value.size()};
    SbAlgorithmPtr algorithm(SBAlgorithmCreate(&sequence));
    if (!algorithm) {
        return layout;
    }
    SbParagraphPtr paragraph(SBAlgorithmCreateParagraph(
        algorithm.get(), 0, styled_text.value.size(), base_level(styled_text.direction)));
    if (!paragraph) {
        return layout;
    }

    TextDirection paragraph_direction =
        direction_from_level(SBParagraphGetBaseLevel(paragraph.get()));
    layout.direction = paragraph_direction;
    const float wrap_width = styled_text.wrap != TextWrap::NoWrap && styled_text.bounds.width > 0.0f
                                 ? styled_text.bounds.width
                                 : 0.0f;

    std::set<uint32_t> cluster_boundaries;
    cluster_boundaries.insert(0);
    cluster_boundaries.insert(byte_size);
    for (const auto& span : resolved_spans) {
        const auto shaped = shape_span_range(span, span.span.source_byte_begin,
                                             span.span.source_byte_end, paragraph_direction);
        cluster_boundaries.insert(span.span.source_byte_begin);
        cluster_boundaries.insert(span.span.source_byte_end);
        for (const auto& glyph : shaped.glyphs) {
            cluster_boundaries.insert(glyph.cluster);
        }
    }

    float y = 0.0f;
    float max_line_height = 0.0f;
    uint32_t line_begin = 0;
    while (line_begin < styled_text.value.size()) {
        // SheenBidi limits each paragraph to its first paragraph separator.
        if (line_begin >=
            SBParagraphGetOffset(paragraph.get()) + SBParagraphGetLength(paragraph.get())) {
            paragraph.reset(SBAlgorithmCreateParagraph(algorithm.get(), line_begin,
                                                       byte_size - line_begin,
                                                       base_level(styled_text.direction)));
            if (!paragraph)
                break;
            paragraph_direction = direction_from_level(SBParagraphGetBaseLevel(paragraph.get()));
        }
        uint32_t mandatory_end = byte_size;
        for (uint32_t i = line_begin; i < styled_text.value.size(); ++i) {
            if (styled_text.value[i] == '\n') {
                mandatory_end = i;
                break;
            }
        }

        uint32_t line_end = mandatory_end;
        if (wrap_width > 0.0f) {
            uint32_t best = line_begin;
            for (uint32_t candidate = line_begin + 1; candidate <= mandatory_end; ++candidate) {
                if (candidate < mandatory_end &&
                    !(styled_text.wrap == TextWrap::Character
                          ? text_valid_boundary(styled_text.value, breaks, candidate,
                                                cluster_boundaries)
                          : text_legal_line_break_boundary(styled_text.value, breaks, candidate,
                                                           cluster_boundaries))) {
                    continue;
                }
                const float width = range_width(line_begin, candidate, paragraph_direction);
                if (width <= wrap_width || best == line_begin) {
                    best = candidate;
                }
                if (width > wrap_width && best != candidate) {
                    break;
                }
            }
            line_end = best > line_begin ? best : mandatory_end;
        }

        SbLinePtr bidi_line(
            SBParagraphCreateLine(paragraph.get(), line_begin, line_end - line_begin));
        TextLine line;
        line.source_byte_begin = line_begin;
        line.source_byte_end = line_end;
        float line_ascent = 0.0f;
        float line_descent = 0.0f;
        bool has_icon = false;
        float line_height = 0.0f;

        if (bidi_line) {
            const SBRun* runs = SBLineGetRunsPtr(bidi_line.get());
            const SBUInteger run_count = SBLineGetRunCount(bidi_line.get());
            for (SBUInteger run_index = 0; run_index < run_count; ++run_index) {
                const SBRun& run = runs[run_index];
                const uint32_t run_begin = checked_u32(run.offset);
                const uint32_t run_end = checked_u32(run.offset + run.length);
                const TextDirection run_direction = direction_from_level(run.level);
                auto segments = spans_intersecting(run_begin, run_end);
                if (run_direction == TextDirection::RightToLeft)
                    std::reverse(segments.begin(), segments.end());
                for (const auto* span : segments) {
                    const uint32_t segment_begin =
                        std::max(run_begin, span->span.source_byte_begin);
                    const uint32_t segment_end = std::min(run_end, span->span.source_byte_end);
                    if (segment_begin >= segment_end) {
                        continue;
                    }
                    auto shaped =
                        shape_span_range(*span, segment_begin, segment_end, run_direction);
                    auto sorted_clusters = cluster_ends(shaped.glyphs, segment_end);
                    ShapedRun visual_run;
                    visual_run.source_byte_begin = segment_begin;
                    visual_run.source_byte_end = segment_end;
                    visual_run.direction = run_direction;
                    visual_run.bidi_level = run.level;
                    visual_run.glyphs.reserve(shaped.glyphs.size());
                    float pen_x = styled_text.bounds.x + line.width;
                    for (const auto& glyph : shaped.glyphs) {
                        PositionedGlyph positioned;
                        positioned.glyph_id = glyph.glyph_id;
                        positioned.source_byte_begin = glyph.cluster;
                        positioned.source_byte_end =
                            source_end_for_cluster(glyph.cluster, sorted_clusters, segment_end);
                        positioned.position = {pen_x, 0.0f};
                        positioned.advance = glyph.advance;
                        positioned.offset = glyph.offset;
                        positioned.font = glyph.font;
                        positioned.synthetic_font_style = glyph.synthetic_style;
                        positioned.logical_pixel_size = span->span.size;
                        positioned.raster_pixel_size = span->physical_size;
                        if (const auto& icon = span->span.icon) {
                            positioned.is_icon = true;
                            has_icon = true;
                            line_ascent = std::max(line_ascent, -glyph.offset.y);
                            line_descent = std::max(line_descent, glyph.offset.y + icon->size.y);
                        }
                        visual_run.glyphs.push_back(positioned);
                        pen_x += glyph.advance.x;
                    }
                    line.width += shaped.width;
                    line_ascent = std::max(line_ascent, span->metrics.ascender);
                    line_descent = std::max(line_descent, -span->metrics.descender);
                    line_height = std::max(line_height, span->metrics.line_height);
                    line.visual_runs.push_back(std::move(visual_run));
                }
            }
        }
        if (line_height <= 0.0f) {
            line_height = resolved_spans.front().metrics.line_height;
            line_ascent = resolved_spans.front().metrics.ascender;
        }
        if (has_icon)
            line_height = std::max(line_height, line_ascent + line_descent);
        line.height = line_height;
        line.baseline = styled_text.bounds.y + y + line_ascent;
        for (auto& run : line.visual_runs) {
            for (auto& glyph : run.glyphs) {
                glyph.position.y = line.baseline;
            }
        }

        float align_offset = 0.0f;
        const bool final_line = line_end >= styled_text.value.size();
        const float box_width =
            styled_text.bounds.width > 0.0f ? styled_text.bounds.width : line.width;
        if (box_width > line.width) {
            if (styled_text.align == TextAlign::Center) {
                align_offset = (box_width - line.width) * 0.5f;
            } else if ((styled_text.align == TextAlign::End &&
                        paragraph_direction == TextDirection::LeftToRight) ||
                       (styled_text.align == TextAlign::Start &&
                        paragraph_direction == TextDirection::RightToLeft)) {
                align_offset = box_width - line.width;
            } else if (styled_text.align == TextAlign::Justify && !final_line) {
                uint32_t spaces = 0;
                for (uint32_t i = line.source_byte_begin; i < line.source_byte_end; ++i) {
                    if (styled_text.value[i] == ' ') {
                        ++spaces;
                    }
                }
                if (spaces > 0) {
                    const float extra = (box_width - line.width) / static_cast<float>(spaces);
                    float accumulated = 0.0f;
                    for (auto& run : line.visual_runs) {
                        for (auto& glyph : run.glyphs) {
                            glyph.position.x += accumulated;
                            if (glyph.source_byte_begin < styled_text.value.size() &&
                                styled_text.value[glyph.source_byte_begin] == ' ') {
                                glyph.advance.x += extra;
                                accumulated += extra;
                            }
                        }
                    }
                    line.width = box_width;
                }
            }
        }
        if (align_offset != 0.0f) {
            for (auto& run : line.visual_runs) {
                for (auto& glyph : run.glyphs) {
                    glyph.position.x += align_offset;
                }
            }
        }

        layout.metrics.width = std::max(layout.metrics.width, line.width + align_offset);
        layout.lines.push_back(std::move(line));
        y += line_height;
        max_line_height = std::max(max_line_height, line_height);
        if (styled_text.bounds.height > 0.0f && y > styled_text.bounds.height) {
            layout.overflowed = true;
            layout.lines.pop_back();
            y -= line_height;
            break;
        }

        if (mandatory_end < styled_text.value.size() && line_end == mandatory_end) {
            line_begin = mandatory_end + 1;
        } else {
            line_begin = line_end;
        }
    }

    layout.metrics.line_count = checked_u32(layout.lines.size());
    layout.metrics.line_height = max_line_height;
    layout.metrics.height = y;
    return layout;
}

std::vector<TextCoverageGap> TextEngine::unresolved_clusters(const StyledText& text) const
{
    return unresolved_clusters(text, 1.0f);
}

std::vector<TextCoverageGap> TextEngine::unresolved_clusters(const StyledText& text,
                                                             float scale) const
{
    const auto layout = layout_text(text, scale);
    std::vector<TextCoverageGap> gaps;
    std::set<std::pair<std::uint32_t, std::uint32_t>> seen;
    for (const auto& line : layout.lines) {
        for (const auto& run : line.visual_runs) {
            for (const auto& glyph : run.glyphs) {
                if (glyph.is_icon || glyph.glyph_id != 0)
                    continue;
                const auto range = std::pair{glyph.source_byte_begin, glyph.source_byte_end};
                if (!seen.insert(range).second)
                    continue;
                const auto begin =
                    std::min<std::size_t>(glyph.source_byte_begin, text.value.size());
                const auto end = std::min<std::size_t>(glyph.source_byte_end, text.value.size());
                gaps.push_back(TextCoverageGap{glyph.source_byte_begin, glyph.source_byte_end,
                                               begin < end ? text.value.substr(begin, end - begin)
                                                           : std::string{}});
            }
        }
    }
    return gaps;
}

std::vector<TextCoverageDiagnostic>
TextEngine::coverage_diagnostics(const StyledText& text, TextCoverageContext context) const
{
    return coverage_diagnostics(text, 1.0f, std::move(context));
}

std::vector<TextCoverageDiagnostic>
TextEngine::coverage_diagnostics(const StyledText& text, float scale,
                                 TextCoverageContext context) const
{
    auto gaps = unresolved_clusters(text, scale);
    std::vector<TextCoverageDiagnostic> diagnostics;
    diagnostics.reserve(gaps.size());
    for (auto& gap : gaps)
        diagnostics.push_back(TextCoverageDiagnostic{std::move(gap), context});
    return diagnostics;
}

std::optional<GlyphBitmap> TextEngine::rasterize_glyph(FontHandle handle, uint32_t glyph_id,
                                                       float pixel_size) const
{
    return rasterize_glyph(handle, glyph_id, pixel_size, TextFontRegular);
}

std::optional<GlyphBitmap> TextEngine::rasterize_glyph(FontHandle handle, uint32_t glyph_id,
                                                       float pixel_size,
                                                       uint32_t synthetic_style) const
{
    return rasterize_glyph(handle, glyph_id, GlyphRasterRequest{pixel_size, synthetic_style});
}

std::optional<GlyphBitmap> TextEngine::rasterize_glyph(FontHandle handle, uint32_t glyph_id,
                                                       GlyphRasterRequest request) const
{
    FontResource* font = m_impl->find(handle);
    const bool sdf = request.mode == GlyphRasterMode::Sdf;
    const float pixel_size = sdf ? static_cast<float>(kSdfPixelSize) : request.pixel_size;
    if (!font || !set_size(*font, pixel_size)) {
        if (font && sdf) {
            m_impl->diagnose_once("sdf:" + std::to_string(handle.id),
                                  "SDF rasterization unavailable; using grayscale");
            request.mode = GlyphRasterMode::Grayscale;
            return rasterize_glyph(handle, glyph_id, request);
        }
        return std::nullopt;
    }
    const auto fallback = [&]() -> std::optional<GlyphBitmap> {
        if (!sdf)
            return std::nullopt;
        m_impl->diagnose_once("sdf:" + std::to_string(handle.id),
                              "SDF rasterization unavailable; using grayscale");
        request.mode = GlyphRasterMode::Grayscale;
        return rasterize_glyph(handle, glyph_id, request);
    };
    FT_Vector delta{
        static_cast<FT_Pos>(sdf ? 0 : std::min<uint8_t>(request.subpixel_phase, 3) * 16), 0};
    FT_Set_Transform(font->ft_face.get(), nullptr, &delta);
    const FT_Int32 flags =
        sdf ? FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING : ft_load_flags(font->desc.hinting);
    const auto load_error = FT_Load_Glyph(font->ft_face.get(), glyph_id, flags);
    FT_Set_Transform(font->ft_face.get(), nullptr, nullptr);
    if (load_error != 0 || (sdf && font->ft_face->glyph->format != FT_GLYPH_FORMAT_OUTLINE))
        return fallback();
    if ((request.synthetic_style & TextFontItalic) != 0)
        FT_GlyphSlot_Oblique(font->ft_face->glyph);
    if ((request.synthetic_style & TextFontBold) != 0) {
        FT_GlyphSlot_Embolden(font->ft_face->glyph);
    }
    if (sdf) {
        const FT_UInt spread = kSdfSpread;
        // Synthetic emboldening can introduce self-intersecting contours.
        // Compute their distance field from the filled bitmap instead of
        // the outline, which can otherwise carve holes into solid strokes.
        const bool bitmap_sdf = (request.synthetic_style & TextFontBold) != 0;
        if (FT_Property_Set(m_impl->library.get(), bitmap_sdf ? "bsdf" : "sdf", "spread",
                            &spread) != 0)
            return fallback();
        if (bitmap_sdf && FT_Render_Glyph(font->ft_face->glyph, FT_RENDER_MODE_NORMAL) != 0)
            return fallback();
    }
    if (FT_Render_Glyph(font->ft_face->glyph, sdf ? FT_RENDER_MODE_SDF : FT_RENDER_MODE_NORMAL) !=
        0)
        return fallback();
    const FT_GlyphSlot slot = font->ft_face->glyph;
    if (slot->bitmap.pixel_mode != FT_PIXEL_MODE_GRAY &&
        slot->bitmap.pixel_mode != FT_PIXEL_MODE_MONO)
        return fallback();
    GlyphBitmap bitmap;
    bitmap.sdf_px_range = sdf ? static_cast<float>(kSdfSpread) : 0.0f;
    bitmap.raster_pixel_size = normalize_raster_pixel_size(pixel_size);
    bitmap.width = slot->bitmap.width;
    bitmap.height = slot->bitmap.rows;
    bitmap.bearing_x = slot->bitmap_left;
    bitmap.bearing_y = slot->bitmap_top;
    bitmap.advance = {static_cast<float>(slot->advance.x) / 64.0f,
                      -static_cast<float>(slot->advance.y) / 64.0f};
    bitmap.coverage.assign(static_cast<size_t>(bitmap.width) * bitmap.height, 0);
    const int pitch = slot->bitmap.pitch;
    const size_t row_stride = static_cast<size_t>(std::abs(pitch));
    const uint8_t* first_row = slot->bitmap.buffer;
    if (pitch < 0 && bitmap.height > 0) {
        first_row = slot->bitmap.buffer + row_stride * static_cast<size_t>(bitmap.height - 1u);
    }
    for (uint32_t y = 0; y < bitmap.height; ++y) {
        const auto* src = pitch >= 0 ? first_row + static_cast<size_t>(y) * row_stride
                                     : first_row - static_cast<size_t>(y) * row_stride;
        auto* dst = bitmap.coverage.data() + static_cast<size_t>(y) * bitmap.width;
        if (slot->bitmap.pixel_mode == FT_PIXEL_MODE_MONO) {
            for (uint32_t x = 0; x < bitmap.width; ++x)
                dst[x] = (src[x / 8u] & (0x80u >> (x % 8u))) ? 255 : 0;
        } else {
            std::memcpy(dst, src, bitmap.width);
        }
    }
    return bitmap;
}

FontMetrics TextEngine::metrics(FontHandle handle, float pixel_size) const
{
    FontResource* font = m_impl->find(handle);
    return font ? metrics_for(*font, pixel_size) : FontMetrics{};
}

uint32_t TextEngine::glyph_index(FontHandle handle, uint32_t codepoint) const
{
    FontResource* font = m_impl->find(handle);
    return font ? FT_Get_Char_Index(font->ft_face.get(), codepoint) : 0;
}

ShelfAtlasPacker::ShelfAtlasPacker(uint16_t width, uint16_t height, uint16_t padding)
    : m_width(width), m_height(height), m_padding(padding)
{
    m_pages.push_back({});
}

AtlasRect ShelfAtlasPacker::add(uint16_t rect_width, uint16_t rect_height)
{
    if (rect_width + m_padding * 2u > m_width || rect_height + m_padding * 2u > m_height) {
        return {};
    }
    const uint16_t padded_width = static_cast<uint16_t>(rect_width + m_padding * 2u);
    const uint16_t padded_height = static_cast<uint16_t>(rect_height + m_padding * 2u);
    for (uint16_t page_index = 0; page_index < m_pages.size(); ++page_index) {
        Page& page = m_pages[page_index];
        if (page.x + padded_width > m_width) {
            page.x = 0;
            page.y = static_cast<uint16_t>(page.y + page.row_height);
            page.row_height = 0;
        }
        if (page.y + padded_height <= m_height) {
            AtlasRect rect;
            rect.page = page_index;
            rect.x = static_cast<uint16_t>(page.x + m_padding);
            rect.y = static_cast<uint16_t>(page.y + m_padding);
            rect.width = rect_width;
            rect.height = rect_height;
            page.x = static_cast<uint16_t>(page.x + padded_width);
            page.row_height = std::max(page.row_height, padded_height);
            return rect;
        }
    }
    m_pages.push_back({});
    return add(rect_width, rect_height);
}

size_t GlyphAtlasPool::resident_bytes() const
{
    return static_cast<size_t>(std::count_if(m_pages.begin(), m_pages.end(),
                                             [](const Page& page) { return page.resident; })) *
           m_page_bytes;
}

void GlyphAtlasPool::pin(uint16_t index)
{
    if (index < m_pages.size() && m_pages[index].resident) {
        m_pages[index].pinned = true;
        m_pages[index].last_use = ++m_clock;
    }
}

std::optional<AtlasRect> GlyphAtlasPool::place(uint16_t index, uint16_t width, uint16_t height)
{
    auto& page = m_pages[index];
    const uint16_t padded_width = width + 2 * padding;
    const uint16_t padded_height = height + 2 * padding;
    uint16_t x = page.x;
    uint16_t y = page.y;
    uint16_t row_height = page.row_height;
    if (x + padded_width > page_extent) {
        x = 0;
        y += row_height;
        row_height = 0;
    }
    if (y + padded_height > page_extent)
        return std::nullopt;
    page.x = x + padded_width;
    page.y = y;
    page.row_height = std::max(row_height, padded_height);
    pin(index);
    return AtlasRect{index, static_cast<uint16_t>(x + padding), static_cast<uint16_t>(y + padding),
                     width, height};
}

std::optional<uint16_t>
GlyphAtlasPool::eviction_candidate(std::optional<GlyphRasterMode> replacing) const
{
    std::optional<uint16_t> victim;
    size_t tiers[2]{};
    for (const auto& page : m_pages)
        if (page.resident)
            ++tiers[static_cast<size_t>(page.tier)];
    for (uint16_t i = 0; i < m_pages.size(); ++i) {
        const auto& page = m_pages[i];
        if (!page.resident || page.pinned)
            continue;
        if (tiers[static_cast<size_t>(page.tier)] == 1 && page.tier != replacing)
            continue;
        if (!victim || page.last_use < m_pages[*victim].last_use)
            victim = i;
    }
    return victim;
}

std::vector<uint16_t> GlyphAtlasPool::begin_frame()
{
    for (auto& page : m_pages)
        page.pinned = false;
    std::vector<uint16_t> evicted;
    while (resident_bytes() > soft_budget) {
        const auto victim = eviction_candidate(std::nullopt);
        if (!victim)
            break;
        m_pages[*victim] = {};
        evicted.push_back(*victim);
    }
    return evicted;
}

GlyphAtlasPool::Allocation GlyphAtlasPool::allocate(uint32_t width, uint32_t height,
                                                    GlyphRasterMode tier)
{
    if (width > page_extent - 2 * padding || height > page_extent - 2 * padding)
        return {Status::Oversized, std::nullopt, false};
    for (uint16_t i = 0; i < m_pages.size(); ++i) {
        if (m_pages[i].resident && m_pages[i].tier == tier) {
            if (auto rect = place(i, static_cast<uint16_t>(width), static_cast<uint16_t>(height)))
                return {Status::Admitted, rect, false};
        }
    }

    const auto bytes = resident_bytes();
    auto slot = bytes >= soft_budget ? eviction_candidate(tier) : std::nullopt;
    const bool recycled = slot.has_value();
    if (!slot && bytes >= hard_budget)
        return {Status::Saturated, std::nullopt, false};
    if (!slot) {
        for (uint16_t i = 0; i < m_pages.size(); ++i)
            if (!m_pages[i].resident) {
                slot = i;
                break;
            }
    }
    if (!slot) {
        slot = static_cast<uint16_t>(m_pages.size());
        m_pages.emplace_back();
    }
    auto& page = m_pages[*slot];
    page = {};
    page.resident = true;
    page.tier = tier;
    return {resident_bytes() > soft_budget && !recycled ? Status::Overflow : Status::Admitted,
            place(*slot, static_cast<uint16_t>(width), static_cast<uint16_t>(height)), recycled};
}

} // namespace noveltea::text
