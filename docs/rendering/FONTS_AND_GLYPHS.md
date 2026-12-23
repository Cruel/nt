# Fonts and Glyphs

How `TextEngine` picks fonts and shapes lines, how glyphs reach the GPU, and how Stage Text uses the same
path. For reveal, pages and clicks, see [ActiveText](ACTIVE_TEXT.md). For library versions, see the
[dependency policy](../architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md).

## Typography

`typography.yaml` declares Font Families, Text Styles, the default family and style, and a fallback list.
Fields are in `editor/src/shared/project-schema/authoring-typography.ts`. `resolve_typography()` in
`engine/src/core/typography.cpp` applies them in this order, and later wins:

1. Engine defaults.
2. The chosen or default Text Style, starting from its oldest `extends` parent. OpenType features merge by
   tag. Outline, shadow and glow each replace the parent's as a whole.
3. Locale overrides, from the parent locale to the active one.
4. Markup on the span.

## Fonts

A Font Family maps one regular face, and optional bold, italic and bold italic faces, to an alias.
`TextEngine::resolve_font()` chooses as follows:

- An empty alias means the Project's default family. An unknown alias also uses it, with one diagnostic.
- An exact face wins. For bold italic without its own face, the italic face comes next, then bold.
- FreeType synthesizes whatever is still missing. If the family turns off `syntheticStyles`, the regular
  face is used instead, with one diagnostic.
- Underline and strikethrough never select a face. They are quads placed with the face's own metrics.
- A character missing from the face is tried in the fallback families, and finally in `sys`.

`sys` is the bundled Liberation Sans, regular only. It is always available, but it is not the Project
default unless the Project says so.

Loading runs in the background. `TextFontAssetLoader` reads the bytes, and registers the family with
the renderer's `TextEngine` on the owner thread. A family whose regular face fails is rejected. A missing
optional face only causes a diagnostic.

## Font coverage

`font_coverage_tool.cpp` shapes every Message in each locale with that locale's font list, and reports
characters no font can show. `noveltea validate` runs it. It uses `TextEngine`, so it agrees with the
game. When a Composition input offers several `allowedStyles`, every one of them is checked.

An export that drops unused Assets keeps the default family and style, the fallback list, and the fonts and
icons used by the included languages. Unused styles, and fonts only they use, are left out.

## Shaping and lines

1. SheenBidi finds the direction of each paragraph.
2. libunibreak finds line, word and character boundaries. Joined emoji count as one character.
3. HarfBuzz shapes each run, including Latin.
4. Lines break only where UTF-8, characters and HarfBuzz clusters all allow it.
5. SheenBidi runs again on each finished line, because wrapping changes the visual order.
6. Glyphs are aligned and returned as `PositionedGlyph`, with face, glyph ID and synthetic style.

## Glyph atlas

`BgfxGlyphAtlas` stores glyphs in 1024x1024 R8 pages, with a two-pixel border around each glyph. A page
holds one of two kinds:

| Kind | Used for | Cache key |
| --- | --- | --- |
| Grayscale | Plain, untransformed text up to 32 physical pixels | Face, glyph, style, size, and one of four horizontal quarter-pixel positions |
| Distance field (SDF) | Larger, transformed, 3D, outlined, shadowed, glowing or Material text | Face, glyph, style. Always rasterized at 48 pixels with a spread of 8 |

- `select_glyph_raster_mode()` chooses the kind. Shaders tell them apart by the glyph's SDF range, which
  is 0 for grayscale.
- A glyph that cannot become a distance field, such as one from a bitmap font, uses grayscale.
- Synthetic bold distance fields are made from a bitmap. Emboldened outlines can overlap themselves and
  leave holes.
- Pages used in a frame are pinned. When memory passes 8 MiB, the least recently used free page is
  reused, but each kind keeps at least one.
- One frame may grow to 16 MiB. The extra is released at the next frame. Beyond that, or when a
  glyph is larger than a page, the glyph is skipped with one diagnostic.

## Stage Text

Stage Text is a text attachment on a Stage Node. It uses the same shaping and glyphs, on Canvas and in 3D.

- `resolve_stage_text()` prepares it before the Stage is published. A missing font, glyph, icon or
  Material rejects the new Stage, and the previous one stays.
- It accepts literal text or a Message, never Lua. Text passed in through a Composition input is literal.
- The prepared text keeps its leases on fonts, icons, Materials and textures while it is shown.
- `reveal` can be animated with the `textReveal` Motion Track. Changing it does not shape the text again.
- Vertex space for fully revealed text is reserved in advance, including hidden text, so a later reveal
  cannot run out. `full_reveal_quad_budget()` counts it.
- Selection bounds include room for outline, glow and shadow. Movement from a custom vertex shader does not
  change bounds or 3D depth sorting.
- 3D text and icons test depth but do not write it.

## Not supported

Color emoji, SVG glyphs, hyphenation dictionaries, Arabic kashida justification, text selection and a
caret. RmlUi text does not use this path.
