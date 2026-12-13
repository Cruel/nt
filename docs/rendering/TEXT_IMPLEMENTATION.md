# Text Implementation

## Status

NovelTea now has an engine-owned Unicode text path that is separate from RmlUi.
RmlUi still uses its own font engine and render geometry.

Implemented:

- Public boxed `Text` primitive with UTF-8 value, font face, pixel size, bounds, color/alpha, horizontal alignment, base direction, language, wrap mode, and transform.
- Backend-neutral `TextLayout` result with source byte ranges, HarfBuzz clusters, visual bidi runs, positioned glyphs, metrics, and overflow reporting.
- FreeType face loading through `AssetManager::read_binary`; no platform-path font opening in the text path.
- Runtime systems should request prepared fonts through `AssetManager::load_font(FontAssetRequest)` rather than duplicating font-default, `sys`, or style-fallback policy. The current typed font loader is backed by `TextEngine`, which remains responsible for FreeType/HarfBuzz operations.
- HarfBuzz shaping for all engine text, including Latin.
- SheenBidi paragraph and line run resolution using UTF-8 byte offsets.
- libunibreak line, word, and grapheme boundary data for wrapping decisions, with a small ZWJ post-process so emoji ZWJ sequences are not split by NovelTea wrapping.
- On-demand FreeType grayscale and canonical SDF glyph rasterization by shaped glyph ID, including physical quarter-pixel X phases for small untransformed grayscale text.
- Bounded, frame-pinned grayscale/SDF atlas preparation with single-channel R8 uploads and the text-specific five-attribute shader ABI.
- bgfx coverage shader that samples alpha coverage and multiplies by vertex/style alpha.
- CPU text tests for UTF-8 clusters, combining marks, emoji ZWJ boundary behavior, kerning, Arabic shaping, mixed bidi runs, explicit newlines, NBSP, CJK break opportunities, wrapping, alignment, overflow, stable metrics, and atlas packing.
- Localization font-coverage validation uses `TextEngine::coverage_diagnostics` through the native tooling embedded in the `noveltea` CLI. The public `noveltea validate` command runs the check automatically, while the editor uses the private `noveltea __editor-native font-coverage` operation and caches results per locale by effective text and font content identity. Both paths shape effective locale Message text and locale display names through the Project/locale font stack plus the safe system fallback and report unresolved clusters with locale/Message/source-path/font-stack attribution.

## Dependencies

Direct text dependencies:

- FreeType 2.14.3
- HarfBuzz 14.2.1 on vcpkg desktop and Android source builds; Emscripten supplies HarfBuzz 3.2.0 through `-sUSE_HARFBUZZ=1`
- SheenBidi 3.0.0
- libunibreak 7.0

Desktop builds use vcpkg package targets:

- `Freetype::Freetype`
- `harfbuzz::harfbuzz`
- `SheenBidi::SheenBidi`
- `libunibreak::libunibreak`

Web uses Emscripten ports for FreeType/HarfBuzz and pinned source builds for SheenBidi/libunibreak.
Android uses pinned source builds for FreeType/HarfBuzz/SheenBidi/libunibreak in the existing CMake/Gradle flow.

## Pipeline

1. Load font bytes from a NovelTea logical asset path.
2. Create render-thread-owned FreeType and HarfBuzz face/font objects.
3. Analyze UTF-8 paragraph direction with SheenBidi.
4. Collect line, word, and grapheme boundaries with libunibreak.
5. Shape logical directional runs with HarfBuzz.
6. Choose line breaks at valid UTF-8, grapheme, and HarfBuzz cluster boundaries.
7. Re-resolve each final line with SheenBidi and emit visual runs.
8. Align or justify line glyph positions.
9. Rasterize missing glyph IDs on demand with FreeType grayscale or canonical SDF rendering (live text uses grayscale pending #721).
10. Upload glyph coverage into bgfx atlas pages and submit one draw batch per page.

## Offset Rules

Text source remains UTF-8. Public layout source ranges are byte offsets into the original string.
These are not code point indexes, grapheme indexes, glyph indexes, or visual-order indexes.
HarfBuzz cluster values are preserved as UTF-8 byte offsets.

## Atlas Strategy

The atlas preparation layer uses separate grayscale and SDF tiers of 1024x1024 pages with two-pixel guard bands. Grayscale keys include the concrete face, glyph ID, synthetic style, raster size, and one of four X phases. Small untransformed glyphs at up to 32 physical pixels use a fractional FreeType transform and floor-snapped placement. SDF keys use a canonical 48-pixel raster size and 8-pixel spread, independent of draw size. Unsupported SDF glyphs fall back to grayscale at the requested size, with a deduplicated diagnostic.

Atlas upload preparation builds only single-channel R8 coverage. Authored rich-text run
boundaries constrain shaping so a single ligature cannot consume different colors, Materials,
interactive objects or pacing beats. Live playback and focused interactive typography preview
map their authored grapheme cursor to shaped source ranges; static Stage reveal retains its
cluster-index feather contract. Text Style sampler overrides use the referenced image's admitted
texture and sampling; retained Stage bindings are keyed by Material and texture overrides.

Pages referenced during a frame are pinned. Least-recently-used unpinned pages may be recycled; each active tier keeps at least one page. The soft budget is 8 MiB (eight R8 pages), with up to 16 MiB (sixteen R8 pages) temporary frame overflow and reclamation at the next frame boundary. Oversized or unadmittable glyphs are skipped without modifying pinned pages. Existing pages receive region updates.

Live drawing uses R8 red-channel sampling and the five-attribute text vertex layout. Small untransformed unstyled text selects grayscale; larger, transformed, styled, or Material-driven glyphs select canonical SDF. Synthetic bold (including bold italic) uses FreeType's bitmap-to-SDF renderer after unhinted grayscale rasterization: emboldened outlines can self-intersect and produce holes in the outline-based distance field. Both paths retain the same canonical size and spread. The shader uses the per-glyph SDF range to distinguish the tiers. See [Shader](../engine/SHADER.md) for the text Material interface.

The Linux texture-sampling capture and verifier and the Web glyph-atlas smoke
exercise actual R8 grayscale/SDF texels, guard bands, four distinct grayscale
phase uploads against CPU coverage, and the live underline/strike quads. Use
`cmake --build --preset web-debug --target noveltea-web-glyph-atlas-smoke` for
the dedicated browser witness; its viewport capture intentionally excludes
unused backbuffer capacity.

## Threading

The first implementation is render-thread-owned. FreeType faces and HarfBuzz fonts are mutated when setting the requested pixel size, so callers must not use one `TextEngine` concurrently from multiple threads.

## Font Styling

ActiveText uses strict BBCode v1. Formatting spans are `[b]`, `[i]`, `[u]`, `[s]`,
`[style=id]`, `[font=family]`, `[size=pixels]`, and `[color=#rrggbbaa]`.
`[fx=material parameter=value]` selects a single ActiveText Material for a span; an inner
Material overrides the outer one. Object links use `[obj=id]`. Double brackets represent
literal brackets, so the former shorthand is no longer an object link. Legacy effect tags
and CPU displacement/easing are removed; kinetic effects are shader Materials.
The parser preserves pacing beats separately from visual formatting, and authored references
are checked at project validation. Plain text and interpolated ActiveText message arguments
are treated as literal text rather than authored BBCode.

Inline icons use the void tag `[icon=asset-id scale=1 align=center tint=none]`.
The asset must be an Image Asset; optional scale is finite and between 0.25 and 4,
alignment is `center`, `baseline`, or `bottom`, and tint is `none`, `current`, or
a hexadecimal RGB/RGBA color (`#rgb`, `#rrggbb`, `#rrggbbaa`). Each icon is a single
U+FFFC object-replacement character in parsed text with its own typed run metadata.
It inherits surrounding text style and pacing, is legal in static ActiveText, and
counts as one pagination/reveal unit. The tag has no closing form. Icon references
participate in package retention and locale-aware texture residency; dynamically
generated Lua references must be included through `additionalDependencies`.
An unavailable dynamic icon is omitted from mandatory texture requests; the
asset gate reports a nonblocking, bounded advisory once per missing Asset ID
and package binding. The presentation bridge delivers these advisories separately
from publication errors so the host can report them without rejecting a candidate.

For live ActiveText, the presenter resolves each page's Image Assets against the active text
locale. Compiled dimensions determine the advance before a texture is available. Each icon has
its own styled span, so SheenBidi orders it with the surrounding text and line breaking treats it
as one cluster. The text engine bypasses font shaping and fallback for that span. Its height is
the span font size times the authored scale. The bottom edge sits on the baseline or at the font
descender, or the center sits halfway up the cap height. Faces without an OS/2 cap height use
70% of the ascender. The line grows above and below the baseline to contain the image.

The presenter retains the page's texture leases. The renderer submits the straight RGBA image
through the regular textured quad program, in visual order with glyphs, after shadows and before
decorations. Clip bounds, tint alpha and fractional reveal apply. Text Materials do not deform
the image. A missing texture leaves the measured space intact and produces a bounded warning.

Focused Stage and Text Style preparation pins authored
icon image sources (including localized realizations) through the same
authoring dependency graph used for other presentation resources.
Stage Text admits all icon texture leases with its shaped layout, using the
selected physical Image Asset's intrinsic dimensions, before publishing a
candidate. A failed mandatory icon leaves the previous Stage intact. Canvas
parallax, flattened groups and World planar/billboard Text use the same
straight-RGBA quad program and occurrence transform as glyph submission.
World Text depth-tests with LEQUAL without writing depth. The full-reveal
geometry budget includes icons even when a Motion Track initially hides them;
the current reveal sample changes alpha and submission, not residency or layout.
Runtime export projects Message icon dependencies from its flattened included
locale catalogs (including source fallback), independently of ordinary Asset
references. Excluded-only icons can be pruned without discarding an icon used
by another contract; flow-prediction dependencies use the same projected
catalogs.

Rich text style metadata for bold, italic, underline, strike, font alias, and font size is preserved through `ActiveTextFrame` and `ActiveTextLayout`. Real font faces take precedence over FreeType synthetic embolden/oblique; glyph cache entries distinguish synthetic styles. Underline and strikethrough use continuous quads over the shaped advances, positioned and sized using the resolved face's metrics (including OS/2 strike metrics when available). Plain and styled text can supply OpenType feature tags to HarfBuzz without changing UTF-8 cluster semantics.

Stage Text is authored on a Stage Node as `text`, with `content` (the existing
plain/active-text Message source), optional `style` (a Typography style ID),
logical `bounds`, alignment, wrapping, `reveal`, `revealFeatherGlyphs`, and
`pixelsPerMeter`. It uses the same structured Message identity and locale
validation as other authored text. Static ActiveText permits formatting and
Material spans but rejects dialogue pacing and object links. Composition
bindings target `text.style`, `text.content`, and `text.reveal`; string bindings
always produce literal plain text. The replace-only `textReveal` Motion Track
channel supplies the occurrence's sampled reveal, separate from authored data.
The Canvas and World realizers retain the shaped glyph layout and sample
reveal independently of shaping. Static focused rendering can sample a Stage,
Composition, or Text Style through the same glyph renderer.

Prepared Text occurrences retain the exact Material, shader program and texture
leases used during admission. Validation checks the entire shaped layout,
including hidden glyphs, without allocating duplicate transient geometry.
Direct Canvas reserves full-reveal glyph geometry before publication, separately
from ordinary quad storage. A glyph can require fill, shadow, underline and
strike quads. The reservation includes hidden occurrences and retained transition
endpoints and is renewed ahead of other transient consumers each frame. Failed
unsubmitted draw preparation rewinds both reservation cursors for exact replay.
Canvas and World geometry use the authored rectangle expanded by a conservative
logical-pixel SDF/outline/glow/shadow envelope. Offscreen text can skip glyph
submission while retaining its geometry for selection and framing. Custom
vertex displacement does not alter the authoritative bounds or World depth sort.

The `text-style` Composition input kind requires a nonempty `allowedStyles`
set and a typed `{kind: text-style, id: ...}` value. Native validation checks
each declared alternative's font coverage for the bound authored Message.
Changing the input domain invalidates the font projection source proof even
when the Project's other semantic validation contributions can be reused.
Runtime export with `excludeUnusedAssets` keeps all structural feature roots,
default/fallback typography, selected locale stacks and static text references;
unused style declarations and exclusively owned faces/Materials can be pruned.
The full declaration graph remains the validation authority. The `sc2:` hash
uses the sorted allowed-style set, not the order or appearance of those styles.

Timed page breaks retain their authored delay through page extraction. The disposable presenter
counts Gameplay clock time only after the current page has fully revealed; click and timer expiry
are alternative triggers for one page transition, never two advances in one update. The next
page starts unrevealed. No timer is added to committed Dialogue state.

Pacing is local to the page: `[speed *2]` multiplies the configured base reveal rate,
while `[speed 60]` supplies an absolute rate. Sentence punctuation defaults to 150 ms
and clause punctuation to 70 ms. A normal click snaps through soft pauses until the next
`[wait]`, locked pause, page boundary, or end. ActiveText semantic skip can bypass locked
pauses only when the caller supplies an already-seen line; unseen lines retain the
authored locked-pause duration. The separate headless FastForward runtime input is
not a presentation pacing input. `[fast]` snaps the preceding page prefix without crossing a
hard stop. A final `[nw]` emits Continue only when the committed runtime permits it.
The active profile's reveal-speed multiplier scales the base rate; instant reveal snaps soft
pacing, including absolute-speed text, without bypassing locked pauses or inline waits.
Session replacement discards disposable pacing timers; the presenter reconstructs from the
committed normalized Dialogue cursor. The TextLog keeps static decoration and named-style
appearance but not object links, font/size overrides, shader Materials or flow beats.

ActiveText shaping and glyph rasterization use the same renderer-owned `TextEngine`. RuntimeUI owns
playback/layout metadata and retains asynchronous typed leases for the project default font plus each
explicit rich-text font alias used by the current document, but delegates styled shaping to the
renderer. All compiled project font assets are registered as typed font-family configurations by
their asset ids, and async private-family finalization publishes the resolved alias into the
renderer-owned registry. Empty rich-text aliases use the project-configured default alias; `sys`
remains the engine fallback. `PositionedGlyph.font` and `PositionedGlyph.glyph_id` therefore come from
the exact FreeType/HarfBuzz face registry that later rasterizes them; renderer code must not remap a
foreign font handle while reusing its glyph ID, because glyph IDs are face-specific. RuntimeUI
initialization requires this renderer-owned styled shaper and does not silently initialize a direct
ActiveText path without it.

The longer-term plan is tracked in [`docs/rendering/plans/TEXT_FONT_STYLE_PLAN.md`](plans/TEXT_FONT_STYLE_PLAN.md). It separates concrete `FontHandle` values from logical font families, prefers registered real bold/italic faces when available, and falls back to synthetic style when only a regular TTF is provided.

## Deferred

- RmlUi/NovelTea text unification
- ICU or cpp-unicodelib
- Live SDF/R8 shader activation (#721), MSDF, MTSDF, and `msdfgen`
- Generic rich text spans and styled-span layout for non-ActiveText text
- Generalized authored font-family policy beyond the implemented StyledText preferred-family/fallback chain and locale validation stack
- Color emoji and SVG glyph rendering
- Dictionary hyphenation
- Arabic kashida justification
- Selection, caret, and editor navigation UI
- Lua bindings for the new text API
