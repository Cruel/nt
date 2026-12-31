# Canonical Sparse YAML Projection, Bare Single-Target References, and Inline Text Icons

Status: accepted (2026-12-13; specification: `Cruel/nt#787`; V2 integration: `#794`; follows ADRs `0007`, `0011`, and `0012`). See [certification ledger](../archive/reports/canonical-yaml-and-vn-loop-certification.md).

## Decision

Establish three durable authoring and text-presentation boundaries across NovelTea's workspace YAML
projection, Agent Kit schema/reference generation, `TextEngine` / `BgfxTextRenderer`, and runtime
UI without violating `docs/architecture/MODULE_BOUNDARY_POLICY.md`,
`docs/architecture/SCHEMA_VERSION_POLICY.md`, or six-axis runtime invariance (ADR `0003`):

1. **Schema-Driven Bare Single-Target References & Flat `TextContent` (Fail-Closed Atomic V1 Cutover):**
   - **Single-target references on disk:** Every statically known collection or registry reference in
     physical Project YAML—across all **19** record collections (17 sparse families plus `layouts`
     and `variables`), `project.yaml`, `typography.yaml`, `i18n/project.yaml`, and localized asset
     override files (`i18n/assets/*.yaml`), including `registry: interactableInstances` and
     discriminated-union fields such as `sceneGameplayInstanceRefSchema.interactable`—serializes
     strictly as a bare string ID (e.g., `asset: hardcover-book`, `interactable: primary-target`,
     `regular: dejavusans`). Nullable single-target references pass `null` through unchanged. Both
     TypeScript workspace codecs and native C++ (`SparseSourceProjection` in
     `tools/project_authoring/contracts.cpp`) reject single-target
     `{ $ref: { collection | registry, id } }` wrappers fail-closed under
     `docs/architecture/SCHEMA_VERSION_POLICY.md`, closing the prior TS-vs-C++ read divergence.
   - **Polymorphic exception & internal normalized model:** Keep `{ $ref }` in physical YAML
     strictly for **`CompositionContract` resource values** (`compositionResourceReference`,
     including `authoring-tests.ts` `expectInputs`, where a bare string is a literal `String` value).
     Retain `{ $ref: { collection | registry, id } }` inside the in-memory normalized JSON model
     (`AuthoringProject`, `semantic_graph.cpp`, `native_compiled_project.cpp`, and Editor internals)
     so reference-walking and usage-indexing infrastructure stays uniform. Segment `data.kind`
     injection out of `SparseSourceProjection` and emit declarative projection metadata in
     `contracts.json` from `editor/scripts/generate-native-schema.mjs` so TypeScript codecs,
     `contracts.cpp`, `room_session.cpp` (retiring the hardcoded 12-field `compact_spatial_fields`
     helper), `tooling_native_project_fmt.cpp`, and `schema-reference-source.ts` execute one shared
     contract.
   - **Flat `TextContent` on disk:** Replace the nested `{ source: { kind: inline | localized |
     lua-expression, ... }, markup: plain | active-text }` wrapper atomically across every record
     family (including `stageTextSchema.shape.content`, which preserves its no-`lua` constraint)
     with one canonical physical YAML representation:
     - Plain inline text: bare string `"Hello."` (sole physical spelling for `inline` + `plain`;
       defaulting `markup` to `plain` prevents literal `[` characters in plain prose from becoming
       BBCode parse errors).
     - ActiveText inline text: `{ text: "Hello [b]world[/b]", markup: active-text }`.
     - Localized text: `{ localized: "intro.greeting" }` (plus optional `markup: active-text`,
       omitted when `plain`).
     - Lua text expression: `{ lua: "return ..." }` (plus optional `markup: active-text` and
       `additionalDependencies`, omitted when empty).
     - Fail closed across both TypeScript and native C++ on the retired `{ source: { kind, ... } }`
       wrapper and on `{ text: "..." }` with omitted or `"plain"` `markup`. Export `TextContent`
       and `StageTextContent` root metadata in `editor/scripts/native-schema/sources.ts` so
       `contracts.json` drives physical-to-normalized projection and RFC 6901 diagnostic/patch
       pointer remapping (`diagnostic_location_index.cpp`, `working_diagnostic_locations.hpp`,
       `room_session.cpp`).
   - **Single source of truth for Agent Kit & formatting:** Extend `sourceSchemaReferenceJson()`
     (`editor/src/shared/project-schema/schema-reference-source.ts`) to cover `project.schema.json`,
     `typography.schema.json`, `localization.schema.json`, `registry: interactableInstances`, flat
     `TextContent`, omitted nested `label`s, and the shared omission rules so generated
     `.noveltea/agent/schemas/*.schema.json` and `.noveltea/agent/reference/*.md` files match the
     physical YAML contract directly.

2. **Comprehensive Semantic-Default Compaction for Dialogues, Scenes, and Tracked YAML:**
   - Preserve explicit stable `id` fields, top-level record `id`/`label`, union `type`/`kind`
     discriminators, geometry/coordinates, and non-default gameplay policies, while extending
     declarative projection/compaction metadata (`contracts.json` generated from the TypeScript
     defaults registry) across Dialogues, Scenes, `project.yaml`, `typography.yaml`, and
     `i18n/assets/*.yaml`:
     - Support sibling-dependent omission (`label === id` on Scene Events, Scene Inputs, Scene
       Outcomes, Dialogue Blocks, Dialogue Stage Slots, and Dialogue Media Slots while keeping
       normalized Zod schemas requiring `label: z.string().min(1)`), partial-object omission
       (Scene `timeline` omitting `{ trackId: "main", startMs: 0, durationMs: 0 }` and zero
       `startMs`/`durationMs` or default `trackId: "main"` individually; Dialogue cue `position`
       omitting `{ start: 0, order: 0 }` and `order: 0`), union-variant-scoped defaults across
       Dialogue cues and Scene Event variants, and parameterized `i18n/assets/<locale>.yaml` paths.
     - Keep structured `cues:` as the sole physical Dialogue YAML representation (the
       `[nt-cue ...]` in-editor markup view was later retired; see
       [ADR 0028](0028-voice-playback-prepared-speech-tracks-and-dialogue-reveal-authority.md)).
     - Audit and preserve remaining workspace YAML owners (`traits.yaml`, `editor.yaml`,
       `i18n/project.yaml`, `i18n/messages.yaml`, `i18n/locales/*.yaml`, `i18n/usage-notes.yaml`,
       `i18n/tracking.yaml`, `i18n/orphans.yaml`) under `noveltea fmt`.
   - **Comment-preservation contract:** AST-backed Editor saves preserve untouched and commented
     explicit defaults; `noveltea fmt --strip-defaults` skips any key (including `label === id`)
     carrying a YAML comment or commented descendant, proves normalized semantic equivalence before
     writing, and emits idempotent canonical sparse YAML for uncommented defaults.

3. **Inline `[icon]` Tokens in BBCode v1 (`ActiveText`, `Stage Text`, and `TextLog` / `Dialogue Window`):**
   - Add a self-closing void BBCode v1 tag `[icon=<asset-id> ...]` referencing an `AssetKind::Image`
     Asset (`<asset-id>` reuses existing `AssetId` / `valid_id()` identifier rules; closing
     `[/icon]` fails parse; `[nw]` must still end text after any `[icon]`). Optional
     whitespace-separated attributes may appear in any order (duplicate attribute keys, `NaN`/`inf`,
     out-of-range values, invalid syntax, or missing/non-`Image` Assets fail closed with
     `rich_text.invalid_tag`):
     - `scale=<float>` in `[0.25, 4.0]` (default `1.0`), sizing icon height to `scale * fontSize`
       while preserving natural image aspect ratio (`width = height * naturalWidth / naturalHeight`).
     - `align=center | baseline | bottom` (default `center`).
     - `tint=none | current | #rgb | #rrggbb | #rrggbbaa` (default `none` = white `#ffffffff`;
       `current` multiplies by the enclosing span text color; hex applies an explicit RGBA tint).
   - **Parse-time unit accounting, shaping & alignment math:**
     - `core::parse_rich_text()` emits Unicode `U+FFFC` in `RichTextRun::text` and `plain_text` for
       each `[icon]` run so `paginate_rich_text`, `ActiveTextPlayback`, and `ActiveTextPresenter`
       uniformly count 1 reveal unit / 1 logical cluster / 1 source grapheme per icon, while
       existing Dialogue cue raw-codepoint offset semantics remain intact.
     - Feed intrinsic `(width, height)` from `core::compiled::AssetResource` into `StyledText` /
       `ActiveTextLayoutOptions` (restricting `1:1` fallback to metadata-less synthetic unit tests
       so live rendering never reflow-pops on texture arrival). Segment inline object runs before
       HarfBuzz `shape_with_font` (avoiding `glyph_id == 0` fallback font scans) while preserving
       `SheenBidi` visual ordering and `libunibreak` atomic non-splitting line wraps.
     - Vertical alignment relative to baseline $y_b$ (Y-down): `baseline` places the icon bottom at
       $y_b$; `bottom` places the icon bottom at $y_b + \text{descender}$ (line bottom); `center`
       centers the icon vertically on the font cap midline $y_b - 0.5 \cdot H_{\text{cap}}$ (using
       OS/2 `sCapHeight` when present, else $0.7 \cdot \text{ascender}$). Icons extending above
       ascender or below descender expand the line's effective ascent/descent so rows never overlap.
     - Icons participate in enclosing `[obj=...]` hit rects and continuous `[u]`/`[s]` decoration
       quads.
   - **Residency ownership & Lua dynamic icons:**
     - `FeatureContractGraph` traverses `[icon]` edges on spatial/presentation text nodes
       (`Stage Text`, `Composition`, `Typography`, `Text Style`), while `compiled_package`
       (`excludeUnusedAssets`), `MandatoryAssetGate`, and `StructuredPrefetch` traverse Dialogue,
       Scene, `i18n/messages.yaml`, and localized `i18n/assets/*.yaml` `[icon]` edges across all
       included locales.
     - Message interpolation arguments remain literal escaped text. Dynamic `{ lua: ... }`
       `TextContent` returning `[icon=<id>]` at runtime is permitted only when the image Asset is
       declared in `additionalDependencies`; otherwise an unbundled or unloaded icon skips drawing
       safely with a deduplicated diagnostic.
   - **Multi-surface rendering & straight-RGBA8 contracts:**
     - **RmlUi `<nt-active-text>` & `Stage Text` (`2D Canvas` + `3D World`):** `TextureAsset`
       uploads straight RGBA8 (`bgfx_typed_asset_loader.cpp`). Submit `[icon]` quads via a
       straight-RGBA textured quad shader/vertex-layout path compatible with both 2D clip rects
       (`2D Canvas` `zpos`/`zzoom`/`flatten`) and `3D World` (`pixelsPerMeter`, planar and
       `y_axis`/`full` billboards with `LEQUAL` depth testing and depth-write off), interleaved in
       layout order with glyph/shadow/decoration batches. Fractional `glyph_reveal_progress` in
       `(0, 1)` smoothly modulates icon alpha alongside text alpha (`<= 0` omits submission). Inside
       `[fx=...]`, icons inherit reveal alpha and render without `R8` text-shader vertex or fragment
       warping.
     - **Stage `Text` atomic leases & 3-site upfront reservation:** Store icon
       `AssetLease<TextureAsset>` leases on `PreparedStageText` / `StageTextMaterialResources`
       admitted atomically prior to publication (so late texture failure preserves prior committed
       pixels, interaction state, and leases), and account for full-reveal icon quads independent of
       current `reveal` across all three Stage `Text` capacity reservation sites
       (`DirectCanvasDemand::add_output`, `GeometrySubmission::admit_direct_canvas`, and
       `StageSurfaceExecutor::account_text`). Traverse `sample_text` `[icon]` dependencies inside
       `prepare_focused_working` for `noveltea render text-style` and Editor previews.
     - **`TextLog` & prior `Dialogue Window` (`static_text_body_rml`):** Do not add an ad-hoc
       `asset:<id>` URI scheme to RmlUi's file interface. Pass `CompiledProject` and active
       `textLocale` into `static_text_body_rml()` to resolve `[icon=<id>]` to its concrete localized
       `project:/...` URI, retain bounded `AssetLease<TextureAsset>` handles in `RuntimeUI` for
       icons present in active `Dialogue Window` and visible `TextLog` entries (reconciling on
       history updates and `textLocale` changes), and emit strictly escaped inline `<img ... />`
       elements using verified RCSS properties (`height: <scale>em`, `vertical-align`, and
       `image-color` for `tint`) while stripping `[fx]`, `[obj]`, `[font]`, `[size]`, and pacing
       beats.

## Considered Options

- **Remove `{ $ref }` from in-memory normalized JSON and TypeScript/C++ schemas as well:**
  Rejected because `AuthoringProject`, `semantic_graph.cpp`, `usages`, and Editor inspectors rely on
  typed `$ref` wrappers internally; eliminating single-target `$ref` at the physical YAML and
  generated Agent Kit projection boundary achieves the authoring readability goal and retires
  `compact_spatial_fields` without destabilizing internal tooling.
- **Accept both flat and nested `TextContent`, or allow `{ text: "..." }` without `markup: active-text`:**
  Rejected under `docs/architecture/SCHEMA_VERSION_POLICY.md` (single current V1 canonical shape per
  boundary) and to keep generated Agent Kit schemas unambiguous.
- **Add an `asset:<id>` URI loader to RmlUi's `AssetRmlFileInterface`:**
  Rejected because `AssetRmlFileInterface` is a low-level filesystem VFS seam without
  `CompiledProject`, locale resolution, or `AssetResidencyManager` tracking; resolving localized
  `project:/...` paths in `RuntimeUI` keeps residency and locale switching explicit and bounded.
- **Serialize `[nt-cue ...]` percent-encoded JSON directly in physical Dialogue YAML:**
  Rejected because percent-encoded JSON blobs inside YAML strings degrade diffs, human/AI editing,
  and per-locale cue placement in `i18n/messages.yaml`.
- **Default bare `TextContent` strings to `markup: active-text`:**
  Rejected because plain prose containing literal `[` (such as `[1]` or `[Draft]`) would become
  BBCode parse errors unless double-escaped.

## Consequences

- Every in-tree Project (`tests/projects/feature-lab`, `tests/projects/spatial-reference-a..f`),
  project creation template, and CLI/Editor test fixture updates atomically across the fail-closed
  bare-reference and flat-`TextContent` cutovers under `docs/architecture/SCHEMA_VERSION_POLICY.md`.
- Track A (canonical sparse YAML, bare references, `noveltea fmt`, and Agent Kit alignment) and
  Track B (inline `[icon]` parsing, residency, layout, and rendering) have zero cross-track code
  dependencies and can integrate and pass focused verification independently, converging at the
  permanent **Reference Fixture G** (`tests/projects/spatial-reference-g`) V2 certification gate
  (`docs/archive/reports/canonical-yaml-and-vn-loop-certification.md`).
- Code symbols, CLI flags, test identifiers, fixtures, and documentation filenames introduced by
  this work use domain-descriptive names rather than temporary planning-stage labels.

<!-- not-in-repo: tests/projects/spatial-reference-a..f -->
