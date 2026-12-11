# Single-File Typography, Hybrid R8 SDF/Grayscale Atlas, Per-Glyph Text Shaders, and Modernized BBCode

Status: accepted (2026-12-10; Phase 3 spatial presentation; specification: #718; qualification: #725, #741; [Phase 3 certification ledger](../architecture/certifications/spatial-phase3-certification.md)).

## Decision

Establish five durable Phase 3 typography and text-presentation boundaries across authoring,
backend-neutral text/spatial contracts, and bgfx realization:

1. **Single-file project typography (`typography.yaml`), `Font Family`-backed stacks, and deterministic resolution:**
   - Consolidate `defaultFontFamily`, `defaultStyle`, `fallbackFontStack`, `fontFamilies`
     (`regular` plus optional `bold`, `italic`, `boldItalic`, and `syntheticStyles` defaulting to
     `true`), and `styles` (reusable `Text Style` presets with acyclic `extends`, `outline`,
     `shadow`, `glow`, `openTypeFeatures`, optional default `active-text` Material, and
     `localeOverrides`) into one optional Project root file `typography.yaml`, mirroring
     `traits.yaml` across working-source authority, native sessions, semantic graph, clean
     validation, portable bundle round-trips, and focused preparation.
   - Atomically remove `settings.text` (`defaultFont`, `fontStack`) from `project.yaml` and
     upgrade project and locale `fontStack` entries from raw font `Asset` references to
     `Font Family` IDs under `SCHEMA_VERSION_POLICY.md`.
   - Resolve effective typography in one deterministic order shared by validation, font coverage,
     runtime, and focused preview:
     1. Engine defaults (`sys`, `24px`, white, `lineHeight: 1.2`, `letterSpacing: 0`,
        `syntheticStyles: true`).
     2. `typography.yaml` `defaultStyle` (or explicitly referenced style) with acyclic `extends`
        chain merged base-to-child (scalar fields replace; `openTypeFeatures` merge by tag key;
        `outline`/`shadow`/`glow` objects replace cleanly per style).
     3. Active `localeOverrides` walking the locale parent chain (e.g., `fr-CA` → `fr`), applying
        `fontFamily`, `sizeScale`, `lineHeight`, and `letterSpacing`.
     4. Inline BBCode span stack (`[style=]`, `[font=]`, `[size=]`, `[color=]`, `[b]`, `[i]`,
        `[u]`, `[s]`, `[fx=]`).
   - Register `Font Family` and `Text Style` edges in `FeatureContractGraph` so referenced faces,
     inheritance chains, locale overrides, and text Materials participate uniformly in validation,
     `excludeUnusedAssets` packaging, mandatory readiness, and per-style font-coverage checking.

2. **Hybrid `R8` glyph atlas (4-phase subpixel-X grayscale + FreeType `FT_RENDER_MODE_SDF`) with bounded LRU eviction:**
   - Replace `RGBA8` alpha-only glyph pages with single-channel `R8` `1024x1024` pages (75%
     per-texel storage reduction for equal-size pages), capped by a configurable soft memory
     budget defaulting to 8 MiB (up to 8 pages) across Desktop, Web, and Android, with
     frame-boundary LRU eviction of unpinned pages.
   - Pin every page referenced by queued draws for the active frame. If a single frame exceeds the
     8 MiB soft budget while all pages are pinned, allow bounded temporary overflow up to a 16 MiB
     hard ceiling with a deduped diagnostic and reclaim back to 8 MiB at the next frame boundary;
     if the hard ceiling is exceeded or a glyph exceeds a page, skip that glyph with a deduped
     diagnostic without corrupting committed pages.
   - Use two rasterization tiers with zero new third-party dependencies (header-verified
     `FT_RENDER_MODE_SDF` support in vcpkg/Android FreeType 2.14.3 and Emscripten's FreeType
     2.13.3 port, qualified at runtime on target backends):
     - **Grayscale subpixel-X tier:** Unstyled 2D body text at physical pixel size `<= 32px`
       without outline/shadow/glow, non-identity scale/rotation, or an active `[fx]` Material uses
       `FT_RENDER_MODE_NORMAL` with 4 quantized physical subpixel-X phases (`0.0`, `0.25`, `0.5`,
       `0.75` px via FreeType fractional transform shift and floor-snapped quad placement).
     - **SDF tier:** Outlined, shadowed, glowing, scaled/rotated, `[fx]`-shaded, large (`> 32px`),
       or `3D World` text uses `FT_RENDER_MODE_SDF` rasterized once per resident SDF cache key at a
       canonical 48px size (8px spread, 2px tile guard band) into separate `R8` SDF pages, rendered
       with screen-space derivative anti-aliasing. If an admitted glyph cannot produce an SDF
       (e.g., bitmap-only font), fall back deterministically to grayscale (`sdf_px_range = 0`)
       with a deduped diagnostic.
   - Retire legacy renderer approximations (double-pass bold offset, quad italic shear, and `_`/`-`
     glyph decoration draws) in favor of real `Font Family` faces, FreeType synthetic
     embolden/oblique rasterization, and clean font-metric underline/strikethrough geometry quads.

3. **Native SDF `Text Style` styling, 5-attribute per-glyph `active-text` shader ABI, and legacy `TextEffect` retirement:**
   - Retire the hardcoded C++ `enum class TextEffect` (`Fade`, `FadeAcross`, `Glow`, `Nod`,
     `Shake`, `Tremble`, `Pop`, `Test`) atomically with the BBCode v1 parser/codec/fixture cutover
     and unify all visual and kinetic text effects onto the upgraded `active-text` `Material`
     contract.
   - Bound SDF `outline.size` and `glow.radius` cleanly inside the canonical 8px SDF spread
     (`[0, 6]` px in 48px SDF space), and render `Text Style` drop shadows as a dedicated offset
     quad pass sampling the same SDF field with `shadow.softness` so arbitrary shadow offsets
     never bleed across neighboring atlas tiles. Expose shared SDF coverage/outline/shadow/glow
     helpers in `noveltea_shader.sc` so custom `active-text` Materials preserve styling.
   - Activate `R8` atlas sampling (`.r`) atomically with the upgraded 5-attribute `active-text`
     Material role ABI (version 1 in-place): `a_position` (`vec3`), `a_texcoord0` (`vec2` atlas
     UV), `a_color0` (`vec4` fill RGBA × alpha), `a_texcoord1` (`vec4`: logical `cluster_index`,
     normalized cluster index, `line_index`, normalized `0..1` `glyph_reveal_progress`), and
     `a_texcoord2` (`vec4`: `glyph_local_uv.xy`, `baseline_y_px`, `sdf_px_range` where `0` signals
     grayscale mode), plus matching varyings, renderer style uniforms, and premultiplied-alpha
     output. Batching keys on `(page, material_id, material_overrides, style_uniforms)`.
   - **Shared reveal contract:** All glyphs sharing a HarfBuzz shaping cluster share one logical
     `cluster_index` $k \in [0, K-1]$ so ligatures and combining marks reveal atomically regardless
     of RTL visual draw order. Glyphs with `glyph_reveal_progress <= 0` are omitted from draw
     submission (so Materials ignoring `a_texcoord1.w` still honor reveal). Both `ActiveText`
     (paced clock with cluster feather duration) and Stage `Text` (`clamp((r * (K + w - 1) - k) / w, 0, 1)`
     with configurable `revealFeatherGlyphs` $w$, default `1.0`) feed the same normalized `0..1`
     per-cluster progress into `a_texcoord1.w`. Exact pixel comparisons across live playback,
     scrubbing, and CLI capture require matched shaped glyphs, layout, transforms, viewport,
     raster inputs, style, Material parameters, reveal values, clock sample, and renderer
     backend and target configuration. Native/WASM comparisons use documented tolerances.
     Ship 10 canonical built-in
     `active-text` Material presets (`typewriter-fade`, `fade-across`, `wave`, `shake`, `tremble`,
     `nod`, `pop`, `glow-pulse`, `glitch`, `dissolve`).

4. **Atomic modernized BBCode v1 grammar and `Disposable` `ActiveTextPlayback` pacing:**
   - Atomically replace legacy tags (`[a]`, `[bc]`, `[bs]`, `[c]`, `[d]`, `[f]`, `[mat]`, `[o]`,
     `[p]`, `[s=38]`, `[x]`, `[y]`) with one strict, AI-readable BBCode v1 grammar
     using `[...]` delimiters (keeping `{...}` exclusively for ICU placeholders): formatting
     (`[b]`, `[i]`, `[u]`, `[s]`, `[style=]`, `[font=]`, `[size=]`, `[color=]`), single-active-
     material shader spans (`[fx=<material-id> param=val ...]`), non-nesting semantic links
     (`[obj=]`), pacing/flow beats (`[pause <dur>]`, `[pause <dur> lock]`, `[wait]`, `[page]`,
     `[page <dur>]`, `[nw]`, `[fast]`), paired pacing spans
     (`[speed *<mult>]...[/speed]` in `[0.1, 10.0]` or `[speed <cps>]...[/speed]` in
     `[1, 1000]` characters per second, restoring the enclosing speed at `[/speed]`), and unconditional
     `[[` / `]]` literal bracket escaping. The old link spelling `[[label|id]]` renders as
     literal `[label|id]` with no link semantics. Unknown/malformed/unclosed/retired tags and unresolved
     references fail `noveltea validate`; ICU substitution happens strictly as escaped literal
     text so interpolated gameplay variables can never inject tags or asset references.
   - Keep `ActiveTextPlayback` pacing state (timers, punctuation micro-pauses, `[speed]`, reveal
     timestamps) strictly `Disposable` on the owning clock, separate from the committed
     `RuntimeSession` Dialogue reveal cursor. Player click-advance fast-reveals to the next hard
     stop (`[wait]`, `[page]`, or end-of-page) and holds on `[pause <dur> lock]`, while semantic
     `FastForwardInput` / `noveltea test` Skip advances past locks. `[fast]` snaps preceding text
     on the current page only. A timed page starts its timer after reveal reaches the page
     break. A click and expiry in the same update advance the ready page once. `[nw]` emits
     normal continue once on completion after any lock,
     `CausalBarrier`, or awaited voice. `TextLog` preserves safe visual formatting (`[b]`, `[i]`,
     `[u]`, `[s]`, `[color]`, and static style properties of `[style]`) while suppressing kinetic
     default Materials and stripping `[obj]`, `[font]`, `[size]`, `[fx]`, and all pacing/flow tags.

5. **Stage Node `Text` attachment with closed `Composition` domains and `sc2:` Save Contract:**
   - Add a `Text` attachment to `StageAttachment` (never a parallel `TextNode` hierarchy) across
     `2D Canvas` (`zpos`/`zzoom`, painter order, `flatten`) and `3D World` (explicit
     `pixelsPerMeter`, planar or `y_axis`/`full` billboards, depth-tested `LEQUAL` with depth-write
     off and far-to-near transparent sorting by node-origin depth with authored-order tie-breaker).
   - Admit visual/formatting/shader BBCode tags on Stage `Text` and statically reject dialogue-flow
     and interactive tags (`[pause]`, `[wait]`, `[page]`, `[nw]`, `[fast]`, `[speed]`, `[obj]`).
   - Expose pure replace-only `textReveal` (`0..1`) on `Motion Track`. For **Composition Contract**
     bindings on Stage `Text`: add typed `TextStyle` (`TextStyleId`) to `CompositionInputKind` for
     `style` with a nonempty `allowedStyles` list of unique, existing Text Style IDs. Retain
     every allowed style and its transitive dependencies in declared `FeatureContractGraph`
     closure, so pruned packages retain valid non-default choices. Validate all inputs
     against the list, including runtime overrides and restore, and realize the selected
     style at candidate admission. Bind `reveal` to
     `Number` (clamped `[0, 1]`), and bind `content` to `String` **strictly as literal plain
     text** (BBCode disabled on runtime `String` overrides so dynamic inputs can never inject
     prohibited tags or unbundled assets/materials). Precedence follows Authored Base → Composition
     Input Override → `Motion Track` `textReveal`.
   - Keep `Save Contract` on `sc2:`: omit absent `typography` fields so untouched projects retain
     identical hashes. Hash allowed style IDs as a set for each `TextStyle` input. Membership
     changes invalidate prior saves for the Project. Cosmetic typography edits and reordering
     the same choices preserve compatibility.

## Considered Options

- **Top-level `records/text-styles/` collection vs. embedding everything in `project.yaml`:**
  Rejected `records/text-styles/` because a typical game defines 6–12 compact styles (~80–200
  lines total) where one consolidated `typography.yaml` (matching `traits.yaml`) is cleaner for
  humans and AI agents to read and diff; rejected `project.yaml` `settings.text` bloat because
  `project.yaml` already houses export profiles and `interactableInstances`.
- **Single-mode FreeType SDF everywhere vs. adding `msdfgen`:** Rejected SDF-only to protect
  pixel-hinted subpixel-X crispness on dense small-size body copy (including CJK/Arabic);
  rejected `msdfgen` to avoid adding a new shipped C++ dependency under
  `CXX_RUNTIME_DEPENDENCY_POLICY.md` when FreeType ships `FT_RENDER_MODE_SDF` on every target
  platform.
- **Single-pass SDF drop shadows vs. dedicated offset shadow quad pass:** Rejected single-pass
  in-tile offset sampling because large shadow offsets bleed into neighboring atlas tiles or force
  wasteful tile padding; a dedicated offset shadow quad pass reuses the exact same SDF atlas tile
  with clean 2px guard bands and arbitrary offsets.
- **Allowing arbitrary BBCode inside `Composition` `String` `content` overrides:** Rejected
  because runtime strings could inject `[fx]`/`[style]`/`[font]` references absent from static
  `FeatureContractGraph` closure and font-coverage validation; closed `TextStyle` IDs + literal
  plain-text `String` overrides preserve packaging and validation invariants.
- **Keep legacy single-letter BBCode aliases or runtime multi-shader GLSL stitching:** Rejected
  legacy aliases under `SCHEMA_VERSION_POLICY.md` (NovelTea is unreleased); rejected stacked
  multi-shader text stitching to preserve precompiled bgfx Material contracts and cross-platform
  determinism.
- **Add a new `DesiredStageText` save-file map in Phase 3:** Rejected because Phase 2
  `Composition` `inputs` and `set-composition-inputs` already provide validated, save-restorable
  dynamic text/style updates without adding another `save-file` persistence family.

## Consequences

- Each affected V1 contract changes atomically in its owning ticket. Feature Lab migrates
  project typography in #720, its text Material ABI in #721, and its markup in #722.
  #723 owns the Stage Text and focused text-style protocol changes. The roadmap authorizes
  these cutovers with behavioral coverage preserved.
- The pinned `#653` 2D benchmark harness (`scripts/spatial-2d-baseline.py`) keeps its original
  `c1c7a966` baseline evidence intact and adds a benchmark-only mechanical schema-preparation step
  for the extracted archive so the production CLI remains strictly current-only.
- Phase 3 implementation waits on Phase 2 closure (`#684`/`#687`/`#677`) and Linux CLI rendering
  qualification (`#716`); Electron typography editor integration (`#724`) additionally waits on
  `#715` (native editor focused-preparation cutover).
