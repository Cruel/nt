# Text and ActiveText

## Owns / does not own

Owns text that NovelTea shapes and draws itself: ActiveText (Dialogue and Scene lines), Stage Text and
cinematic subtitles. This covers markup, fonts, line layout, glyph textures, reveal and pacing.

Folders: `engine/src/text/`, `engine/include/noveltea/text/`. ActiveText itself is in
`engine/src/active_text*.cpp`, `engine/src/core/rich_text.cpp` and `engine/src/ui/rmlui/`.

Does not own:

- **Text inside Layouts** (menus, buttons, TextLog): RmlUi's own font engine. See
  [runtime UI](../ui/OVERVIEW.md).
- **Text shaders and effects:** [materials and shaders](MATERIALS_AND_SHADERS.md).
- **Loading font files and icon images:** [assets](../assets/OVERVIEW.md).
- **Where Stage Text sits and moves:** [rendering](OVERVIEW.md).
- **Which line is current, and what a click does to the story:** [runtime](../runtime/OVERVIEW.md).

## How it works

1. **Parse.** `parse_rich_text()` turns markup into runs, pacing beats and page breaks. A parse error
   makes the whole text literal, so no half-valid link or Material survives.
2. **Style.** `project_font_config()` in `asset_manager.cpp` resolves every Text Style for each locale
   when a Project loads. Markup then overrides the style for each span.
3. **Load.** The Asset Manager supplies fonts and icons as leases. Structured prefetch makes the
   ones a new presentation needs mandatory.
4. **Shape.** `build_active_text_layout()` sends styled spans to `TextEngine`, which picks font faces,
   shapes with HarfBuzz, orders mixed directions, breaks lines and returns positioned glyphs.
5. **Reveal.** `ActiveTextPresenter` runs `update_active_text_playback()` every frame and reports
   progress to the runtime session. Stage Text gets its reveal value from the Stage instead.
6. **Draw.** `BgfxTextRenderer` rasterizes missing glyphs into the atlas and draws one batch per atlas
   page, Material and style.

`nt-active-text` in a Layout only reserves a box and receives clicks. `Renderer::draw_active_text()` draws
the glyphs in their own bgfx view, above Game UI Layouts and below menus and modals.

Stage Text joins at step 4. `resolve_stage_text()` in `world_presentation.cpp` prepares it, and
`stage_text_paint()` in `stage_canvas_realizer.cpp` samples its reveal and opacity.

## Main files

Under `engine/src/` unless a full path is given:

- `core/rich_text.cpp`: markup parser. `core/rich_text_codec.cpp` stores parsed text
- `core/typography.cpp`: how Text Style fields merge
- `core/compiled_project_codec/typography_decoder.cpp`: reads compiled typography
- `text/text_engine.cpp`: font families, shaping, line breaking, rasterizing, atlas packing
- `text/text_asset_loader.cpp`: loads font families in the background
- `active_text_layout.cpp`: from runs to spans, pages and visible glyphs
- `active_text_playback.cpp`: reveal speed, pauses, waits and page timers
- `ui/rmlui/active_text_presenter.cpp`: joins playback, fonts, icons, clicks and the session
- `render/bgfx/text/bgfx_text_renderer.cpp`: batches, decorations, icons, continue marker
- `render/bgfx/text/bgfx_glyph_atlas.cpp`: glyph cache and textures

Authoring:

- `editor/src/shared/project-schema/authoring-typography.ts`: schema of `typography.yaml`
- `editor/src/renderer/editors/typography/TypographyEditor.tsx`: editor
- `tools/editor_tool/font_coverage_tool.cpp`: finds text the fonts cannot display

## Common changes

### Add a markup tag

1. Parse it in `parse_span()` or `parse_rich_text()` in `rich_text.cpp`. Decide whether static text may
   use it.
2. Store the result in `engine/include/noveltea/core/rich_text.hpp`, and in `rich_text_codec.cpp`.
3. Use it in `active_text_layout.cpp`, where each shaped span gets its font, size and OpenType features, or in `active_text_playback.cpp` for pacing.
4. If it names a record, check it through `validate_reference` in `compiled_project.cpp`,
   `compiled_project_validation.cpp`, `compiled_package.cpp` and
   `tools/project_authoring/native_runtime_artifact.cpp`.
5. Decide what the TextLog keeps, in `ui/rmlui/runtime_ui_data_model.cpp`.
6. Document it for authors in `editor/agent-kit/technical/ACTIVE_TEXT.md`.

### Change reveal speed, pauses or clicks

Timing and defaults are in `active_text_playback.cpp` and its header. Clicks, links and page turns are in
`ActiveTextPresenter::activate()` and `activate_continue()`.

### Add a Text Style field

1. Add it to `authoring-typography.ts`, following [the record route](../engine/RECORD_CHANGE_ROUTE.md#add-a-field).
2. Decode it in `typography_decoder.cpp`, and merge it in `typography.cpp`.
3. Pass it on in `project_span_style()` in `active_text_layout.cpp`.
4. Use it in `text_engine.cpp` if it changes shape, or `bgfx_text_renderer.cpp` if it changes
   appearance. A new appearance value also belongs in the batch key.

### Change which font face is used

Edit `TextEngine::resolve_font()`. The order is in [Fonts and Glyphs](FONTS_AND_GLYPHS.md#fonts).

## Rules

- A Font Family needs a usable regular face. Bold and italic faces are optional.
- ActiveText is never drawn by RmlUi, not even as a fallback.
- One `TextEngine` shapes and rasterizes. A glyph ID is valid only with the face that produced it.
- Glyph cache keys keep regular, synthetic bold, italic and bold italic apart.
- `TextEngine` belongs to the render thread. Do not call it from two threads.
- Source positions are UTF-8 byte offsets, never character or glyph counts.
- Message arguments and plain text are literal. They can never add markup.
- Reveal timers, pages and layouts are disposable. Only the progress reported to the session is saved.
- Fonts and Materials used by new text must be ready before it replaces what is on screen. Icons that are
  not in the package only cause a warning.
- Request fonts through the Asset Manager. Do not repeat its default, `sys` or style rules elsewhere.

## Testing

See [Build and Verify](../build/BUILD_AND_VERIFY.md).

- `noveltea_content_tests` (`tests/core/rich_text_tests.cpp`): markup parser
- `noveltea_text_tests`: shaping, line breaking, font choice, atlas
- `noveltea_ui_tests` (`tests/ui/active_text_*`): layout, playback, presenter
- `noveltea_domain_tests` (`tests/core/typography_tests.cpp`): style resolution
- `noveltea_tooling_tests` (`tests/tooling/font_coverage_tests.cpp`): font coverage
- `native_cli_stage_text_typography`: rendered Stage Text
- `noveltea-web-glyph-atlas-smoke` (`web-debug` preset): the atlas in a browser

## Read more

- [ActiveText](ACTIVE_TEXT.md): pages, pacing, clicks, saving, icons
- [Fonts and Glyphs](FONTS_AND_GLYPHS.md): font choice, shaping, atlas limits, Stage Text drawing
- [ActiveText markup](../../editor/agent-kit/technical/ACTIVE_TEXT.md): every tag and its limits
- [ActiveText Materials](../engine/MATERIAL.md#activetext-materials) and
  [text shaders](../engine/SHADER.md#activetext): effects and shader inputs
- [ADR 0007](../adr/0007-typography-sdf-and-text-shader-contract.md) and
  [ADR 0014](../adr/0014-canonical-sparse-yaml-and-inline-text-icons.md): why typography, glyph textures
  and icons work this way
