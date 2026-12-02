# Spatial Presentation Runtime & Authoring Roadmap (Phases 1–5 + 3D Track)

**Status:** Active — **Phase 1 (`Cruel/nt#652`) in progress** (`#653`–`#658` landed, `#659`–`#662` remaining).
**Last updated:** 2026-12-01 (commit baseline `97f47bae6` on `spec/652-spatial-presentation`).

## Purpose & How to Use This Roadmap Across Sessions

This document is the durable multi-phase handoff for NovelTea's transition to a unified spatial presentation runtime, expressive motion/typography stack, programmable stages, native editor viewport, and opt-in 3D capabilities.

It exists so that each future phase (**Phase 2**, **Phase 3**, **Phase 4**, **Phase 5**, and the parallel **3D Track**) can be grilled, specified, and ticketed in a **fresh conversation** with complete product context, settled architectural invariants, exact Phase 1+ code seams, and concrete open design questions — without relying on prior chat history.

### Starting a Fresh Session for a Future Phase

When starting `grill-with-docs` for any future phase after its prerequisite phase closes, point the agent at:

1. This file (`docs/rendering/plans/SPATIAL_PRESENTATION_ROADMAP.md`) — overall vision, phase boundaries, seams, and that phase's pre-grilling decision frontier.
2. `CONTEXT.md` — canonical domain glossary.
3. `docs/adr/0003-spatial-presentation-runtime.md` — unified `Stage` / `Stage Node` architecture, identity, state/invariance, and Feature Contract vs. Feature Module invariants.
4. `docs/adr/0004-native-editor-viewport-authority.md` — native `FocusedPreviewPresenter`, `NOVELTEA_ENABLE_EDITOR_VIEWPORT`, speculative viewport drag transactions, and `CommandBus` / `Ctrl+Z` authority.
5. `docs/architecture/SPATIAL_STAGE_CONTRACTS.md` — implemented backend-neutral spatial contracts, math, `flatten`, `FeatureContractGraph`, and Room lowering status.
6. `docs/rendering/OVERVIEW.md` — implemented `RenderHost`, `RenderPassContext`, `RenderSurface` pool, and rendering contracts.
7. Phase-specific existing docs as noted under each phase below (e.g., `docs/rendering/ANIMATION_AND_TWEENING.md`, `docs/rendering/TEXT_IMPLEMENTATION.md`, `docs/architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md`).

Then run the standard loop: **`grill-with-docs` → `to-spec` → `to-tickets` → implement continuously green → update this roadmap with reality-driven adjustments → close parent spec**.

---

## Overall Product & Architectural Vision

Every phase in this roadmap serves five long-term goals:

1. **AI-First, Native-CLI-Authoritative Project Authoring:**
   Ordinary, clean, diffable YAML records (`records/rooms/`, `records/stages/`, `records/compositions/`, etc.) are validated, formatted, compiled, tested, and packaged by the headless native C++ `noveltea` CLI with zero graphics-backend dependencies. Humans and AI agents author through the exact same canonical schemas, deterministic validation diagnostics, and `CommandBus` / native transaction boundaries.
2. **Ren'Py-Class VN Expressiveness Plus Hybrid 2.5D/3D Dioramas (Without Becoming a General 3D Engine):**
   Deliver best-in-class visual-novel presentation — declarative timelines/staggers/presets (`MotionTrack`), reactive pointer/spring feel (`ReactiveDriver`), `2D Canvas` `zpos`/`zzoom` parallax, group `flatten`/grid-mesh shaders, high-craft SDF typography with outlines/shadows/glows and per-glyph shader effects, world-projected interactive RmlUi surfaces, Lua-driven minigames, and player QoL (Rollback, Auto-Advance, Skip Seen, Hide UI, cross-save unlocks) — while unlocking genuine hybrid 2.5D/3D exploration dioramas (such as a `3D World` room beneath `2D Canvas` portraits and Screen UI) without taking on ECS, physics, navmesh, or AAA PBR complexity.
3. **One Unified Spatial Presentation Runtime with Modular Opt-In Capabilities:**
   Eliminate the closed 5-family world model (`Background`, `Actor`, `Interactable`, `Prop`, `Environment`) and monolithic renderer facade in favor of one hierarchical **`Stage`** / **`Stage Node`** runtime over a narrow **`RenderHost`** and decoupled engine-layer **Feature Modules**, paired with backend-neutral **Feature Contracts** and compiler-derived `requiredFeatures` / `compiledFeatures` (e.g., `spatial-3d`, distinct from OS permissions under `capabilities`). Ordinary 2D projects derive zero optional feature requirements, allocate zero depth buffers, and suffer no 2D performance regression.
4. **Single Native/WASM Editor Viewport Authority:**
   Eliminate duplicate browser-side presentation mirrors (`AUTHORING_WEBGL_RENDERER`) and React↔iframe `MessageChannel` drag lag by making native/WASM `FocusedPreviewPresenter` + CMake-gated in-canvas `ViewportEditOverlay` (`NOVELTEA_ENABLE_EDITOR_VIEWPORT`, strictly `OFF` in release `noveltea-player` binaries) the single authoritative Stage renderer for both Edit and Preview. React retains workbench chrome (Layers, Inspector, toolbars, undo/redo UI, persistence) and `CommandBus` remains the sole source of truth for edits, Command History, and external AI-agent conflict reconciliation.
5. **Preserved VN Domain Semantics & Six-Axis Runtime Invariance:**
   High-level VN concepts (`Room`, `Character`, `Interactable`, `Scene`, `Dialogue`, `Hotspot`, `Verb`, `FlowExecutor`, `SessionState`, `Save Contract`, `MandatoryAssetGate`, `StructuredPrefetch`) remain intact as semantic authoring and gameplay layers that lower onto `Stage`s rather than collapsing into generic game objects. Every presentation primitive across all phases must uphold the six-axis runtime invariance contract:
   - **Save/Load** reconstruction strictly from authoritative `Desired Presentation State` (never serializing Lua VM, GPU handles, or stateful filter/driver internals).
   - **Rollback** reconstruction cleanly from checkpoints.
   - **Deterministic preview scrubbing** (pure `f(t)` seekable tracks scrub accurately; non-seekable stateful drivers snap neutrally).
   - **Semantic Skip** snapping cleanly to committed desired state.
   - **Deterministic Replay** decoupled from `Disposable` visual hit-test offsets (recording resolved semantic interactions / typed boundary inputs; any stateful visual behavior affecting gameplay outcomes requires explicit reconstructible state or `CheckpointBoundary` semantics).
   - **Pause Clocks** separating `Gameplay` vs. `UnscaledPresentation` time.

---

## Permanent Invariants Locked Across All Phases

These constraints are non-negotiable across Phases 1–5 and the 3D Track (unless explicitly superseded by a new ADR):

- **Repository policies:** Strictly obey `docs/architecture/MODULE_BOUNDARY_POLICY.md` (zero `bgfx` or graphics dependencies in `noveltea_domain`, `noveltea_content`, `noveltea_runtime`, or the headless `noveltea` CLI), `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md` (no C++ exceptions, no compiler RTTI), and `docs/architecture/SCHEMA_VERSION_POLICY.md` (single current schema version, atomic producer/consumer/fixture updates across `cmake/schema_version_policy/contracts.tsv`, strict fail-closed rejection with no legacy fallback decoders).
- **Three-tier `Stage Node` identity:** Every mounted node distinguishes (1) immutable `AuthoredStageNodeId` (record + node path), (2) durable restorable `StageNodeKey` / `SavedStageNodeKey` (`PresentationOwner` projected via `SavedPresentationOwner` remap and `Shell` exclusion rules + `StageMountSlotId` + ordered `Composition` instance paths + terminal node path), and (3) live monotonic `StageOccurrenceId` (preserved across same-mount recomposition, invalidated immediately on unmount/remount).
- **Four-tier state separation:** Immutable Authored Definition → Mounted Instance (`StageOccurrences`) → Authoritative saveable `Desired Presentation State` → `Disposable` Evaluated/Realized State. Permanent mutations from controllers or editor drags never mutate authoritative state synchronously during rendering; they commit only through queued `RuntimeCommandGateway` or Editor `CommandBus` transactions.
- **Explicit dual coordinate spaces & multi-Stage composition:** Each `Stage` is spatially homogeneous (`2D Canvas` Y-down reference frame with `PresentationPlane` + integer painter order + `zpos`/`zzoom` parallax, or `3D World` right-handed Y-up 1 unit = 1 meter with hardware depth testing for opaque geometry and far-to-near sorting for transparent/billboarded content). Multiple Stage outputs compose bottom-to-top into the viewport; `Room` `stages:` list order is the sole stacking order.
- **Single pose ownership for `Camera`:** `Camera` is a `Stage Node` attachment whose pose comes solely from its owning node's `Transform` (no duplicate camera position/orientation store), paired with `Canvas2D`, `Orthographic3D`, or `Perspective3D` projection. For `Canvas2D` cameras, `transform.position: [0, 0, 0]` centers the reference canvas (XY is pan offset from center).
- **Atomic all-or-nothing publication & `AssetLease<T>` safety:** Every `Stage` and Feature Module honors `MandatoryAssetGate`, atomic candidate-to-published swaps, and candidate/current/predecessor `AssetLease<T>` retention. Early or late resource failure leaves previously committed pixels, interaction state, and leases intact.
- **Bounded `Render Surface` DAG:** `RenderHost` owns a bounded generational `RenderSurfacePool` (color-only for `2D Canvas`; opt-in color+depth for `3D World`), one logical producer per surface per frame, validated acyclic producer-before-consumer pass scheduling, premultiplied-alpha compositing, and centralized `RenderHost::surface_uv` / `RenderPassContext::set_camera` backend adaptation.
- **Unbroken regression baseline:** `tests/projects/feature-lab` remains 100% green unchanged throughout the transition, and ordinary 2D projects must maintain parity against the pinned pre-refactor 2D baseline in `docs/architecture/certifications/spatial-2d-baseline.md`.

---

## Multi-Phase Overview & Dependency Map

```mermaid
flowchart LR
    classDef active fill:#1d3557,stroke:#457b9d,stroke-width:2px,color:#ffffff
    classDef next fill:#2b2d42,stroke:#8d99ae,stroke-dasharray: 5 5,color:#edf2f4

    P1["<b>Phase 1 — IN PROGRESS (#652)</b><br/>Unified Stage / Stage Node Runtime<br/>RenderHost · 2D Canvas + 3D Tracer Bullet<br/>Native Editor Viewport (#653–#662)"]:::active

    P2["<b>Phase 2 — NEXT</b><br/>MotionTrack (ATL/Timelines) · ReactiveDrivers<br/>Rich Composition Contracts & Editor UI<br/>Full Legacy Room WebGL2 Deletion"]:::next

    P3["<b>Phase 3 — PLANNED</b><br/>TextEngine SDF Outlines/Shadows/Glows<br/>Per-Glyph Shaders · Modern BBCode<br/>TextNode & TextStyle"]:::next

    P4["<b>Phase 4 — PLANNED</b><br/>Public Lua StageController API<br/>Minigame Contracts<br/>Headless Mock-Outcome Tests"]:::next

    T3D["<b>3D & Rich-Media Track — PARALLEL AFTER P1</b><br/>.glb/.gltf Models · Skeletal/3D Profiles<br/>2.5D/3D Lights & Shadows · Particles<br/>Spine / Live2D Modules"]:::next

    P5["<b>Phase 5 — PLANNED</b><br/>PlayerProfileState · Rollback UI<br/>Auto/Skip/Hide · Audio DSP<br/>Ergonomic YAML Shorthands"]:::next

    P1 --> P2 --> P3 --> P4 --> P5
    P1 -.-> T3D
    T3D -.-> P5
```

| Phase | Tracking | Prerequisite | Core Focus | Primary Exit Proof |
|---|---|---|---|---|
| **Phase 1** | `Cruel/nt#652` (`#653`–`#662`) | None *(Active)* | Unified `Stage`/`Stage Node` runtime, `RenderHost`, `2D Canvas` (`zpos`/`zzoom`/`flatten`), `3D World` tracer bullet + diegetic `LayoutSurface`, `sc2:` save cutover, `ViewportEditOverlay`, internal Lua probe, zero legacy 5-family runtime. | Unchanged `feature-lab` 100% green, YAML-authored Fixtures A & B with rendered-pixel assertions, 2D perf parity vs. `#653` baseline, legacy 5-family runtime deleted. |
| **Phase 2** | TBD *(grill after `#662`)* | Phase 1 (`#662`) | Seekable `MotionTrack` (ATL/timelines/stagger/presets), non-seekable `ReactiveDriver`s, rich `Composition` contracts (`inputs`/`signals`/bindings/overrides/scrubbable preview/editor UI), port legacy Room Edit onto `ViewportEditOverlay` & delete Room WebGL2 mirror. | Scrubbable multi-layer animated Composition & Room fixtures, zero Room WebGL2 renderer code, deterministic save/rollback/scrub/replay across motion & drivers. |
| **Phase 3** | TBD *(grill after Phase 2)* | Phase 1 (recommended after Phase 2) | `TextEngine` real font families, physical-DPI subpixel X, FreeType SDF outlines/shadows/glows, per-glyph shader attributes, modernized BBCode `ActiveText`, `TextNode` & `TextStyle`. | Rendered-pixel typography & per-glyph shader fixtures across Latin/CJK/RTL/emoji, `TextNode` in `2D Canvas` and `3D World`, zero regression on font-coverage CLI validation. |
| **Phase 4** | TBD *(grill after Phase 2/3)* | Phase 1 (recommended after Phase 2) | Public mount-owned Lua `StageController` authoring API, typed minigame contracts with `CheckpointBoundary` rules, headless mock-outcome injection for `noveltea test`. | Authored interactive minigame fixture running in player + passing headless `noveltea test` via mock-outcome injection + Save/Rollback/stale-handle safety. |
| **3D & Rich-Media Track** | TBD *(can split into focused specs after `#662`)* | Phase 1 (`#662`) | `.glb`/`.gltf` model importer & `Model` module, `model-3d`/Spine/Live2D `CharacterPresentationProfile`s, 2.5D/3D `Light` attachments & shadow passes, bgfx particles, 3D group `flatten` & richer 3D editor tooling. | Modular Feature Modules plugging into `RenderHost` + `FeatureContractGraph` with zero core runtime rewrites and zero impact on 2D-only packages. |
| **Phase 5** | TBD *(grill after Phases 2–4)* | Phases 2–4 | Cross-save `PlayerProfileState`, Rollback ring-buffer UI, Auto-Advance / Skip Seen / Hide UI, `miniaudio` DSP filters, ergonomic Dialogue/Scene YAML shorthands, optional retirement of legacy Room `props`/`environments` YAML. | Full VN player loop fixture covering Rollback UI, Skip Seen across saves, audio DSP load/rollback reconstruction, and shorthand YAML compilation. |

---

## Detailed Phase Plans & Pre-Grilling Frontiers

### Phase 1 — Unified Spatial Stage Foundation & Native Editor Viewport (`Cruel/nt#652`)

**Status:** In progress on `spec/652-spatial-presentation`.
- **Completed:**
  - `#653`: Pinned pre-refactor 2D baseline (`docs/architecture/certifications/spatial-2d-baseline.md`, `scripts/spatial-2d-baseline.py`) and extracted `RenderHost`, `RenderPassContext`, and generational `RenderSurfacePool` with acyclic pass scheduling.
  - `#654`: Backend-neutral `Stage`, `Stage Node` (three-tier identity), `spatial_math` (Euler YXZ → quaternion SLERP, `Canvas2D`/`Orthographic3D`/`Perspective3D` cameras, ray/canvas picking), Phase 1 evaluation ceiling, minimum `Composition` (bounded depth/cycle checks), and shared `FeatureContractGraph` with automatic `spatial-3d` derivation.
  - `#655`: `RoomStageProjection` lowering all legacy Room/Scene families + programmatic Room `stages:` mounts into `StageSnapshot` with a tested one-way in-memory bridge, detached Scene lifecycle handling, and semantic hotspot replay decoupling.
  - Cross-wave hardening (`bdf8a761d`, `37159b35f`): `CanvasGridMesh` + `flatten` + `flatten_material` contract & `FeatureContractGraph` traversal, `projection_for_clip_depth` + `RenderPassContext::set_camera`, opt-in `RenderHost::create_color_depth_surface`, and centralized `RenderHost::surface_uv`.
  - `#656`: `StagePresentationBackend` (`2D Canvas`), `zpos`/`zzoom`/`flatten`, atomic publication & `AssetLease<T>` safety, `StageTransitionBackend`, authoritative collapsed operations, and V1 `save-file` codec + `sc1:` → `sc2:` Save Contract cutover.
  - `#657`: Canonical `records/stages/<id>.yaml`, `records/compositions/<id>.yaml`, Room `stages:` mounting, `spatial-3d` under `requiredFeatures`/`compiledFeatures`, and headless CLI link-closure verification *(merges compiled Save Contract changes after `#656`)*.
  - `#658`: `3D World` Feature Modules (`Mesh` box/plane, `Perspective3D`/`Orthographic3D`, billboards, depth-occluded ray picking), cross-space multi-Stage composition, diegetic RmlUi `LayoutSurface` (`Render Surface` → `Material`, UV input, hover `cursor: none`, `pointer_leave`), and player `spatial-3d` advertisement.
- **Remaining in Phase 1:**
  - `#659`: Generalized `FocusedPreviewPresenter` (`Stage`, preserving frozen Room Edit `roomResolution` acknowledgments) and `DevtoolsStageSnapshot` + Trace routing, retiring preview/devtools bridges.
  - `#660`: Internal test-only Lua node-ergonomics probe validating handles, transient spawns, hit events, stale-handle rejection, queued `RuntimeCommandGateway` mutations, pause clocks, and teardown/persistence isolation.
  - `#661`: CMake-gated `ViewportEditOverlay` (`NOVELTEA_ENABLE_EDITOR_VIEWPORT`, `OFF` in release `noveltea-player`), same-frame 2D/3D gizmos on writable `records/stages/<id>.yaml` nodes (nested `Composition` children read-only), speculative drag → `CommandBus` commit, stale-revision rejection, mid-drag `Ctrl+Z` cancel-then-undo, and Edit-only iframe shortcut gating.
  - `#662`: Delete all remaining legacy 5-family runtime scaffolding (`WorldPresentationBackend`, `WorldTransitionBackend`), certify YAML-authored **Fixture A (Static Layered 2.5D Room)** and **Fixture B (Minimal Hybrid 3D Tracer Bullet + diegetic `LayoutSurface` witness)** with rendered-pixel assertions, pass all 12 regression outcomes + unchanged `feature-lab`, and verify 2D performance parity against `#653`.


Before closing `#662`, extract feature-specific Sprite, World Mesh, and LayoutSurface submission
from `bgfx_quad_batch.cpp` into focused drawers that consume `RenderHost` and `RenderPassContext`.
Keep pass ordering, surface allocation and generation checks in the shared render infrastructure.
Extract per-feature preparation from `StagePresentationBackend` while keeping atomic Stage
publication and cross-output ordering in the backend. Verify the split with the hybrid fixture
and the 2D benchmark and counters. After `#659` migrates focused preview and devtools, audit the
remaining readers of the legacy snapshot members before removing the duplicate Room payloads and
both legacy World backends in `#662`.

---

### Phase 2 — Declarative Motion (`MotionTrack`), `ReactiveDriver`s, Rich `Composition`s & Full Room WebGL2 Deletion

**Primary Goals:**
1. Give authors and AI agents Ren'Py-ATL-class declarative animation and reusable animated spatial components without writing Lua for routine motion.
2. Finish the editor viewport cutover started in ADR `0004` by moving legacy flat-2D Room editing onto `ViewportEditOverlay` and deleting the duplicate TypeScript/WebGL2 Room renderer.

**Planned Scope:**
- **Seekable `MotionTrack` (`f(t)`):**
  - Pure, deterministic, scrubbable declarative timelines targeting `Stage Node` transforms, visibility/opacity, and `Material Parameter`s.
  - Keyframes, easing curves, sequential/parallel composition, child stagger, looping/ping-pong, and reusable motion presets.
  - Plugs into the reserved `MotionTrack` evaluation slot between Desired Override and Finite Operations / Disposable layers, supporting explicit **replace** vs. **additive** composition (so ambient breathing/bobbing composes cleanly atop Scene moves without fighting).
  - Deterministic preview scrubbing at any timestamp `t`, clean semantic Skip behavior, and `Gameplay` vs. `UnscaledPresentation` clock policy.
- **Non-Seekable Stateful `ReactiveDriver`s:**
  - Continuous, reactive presentation feel (pointer-follow parallax, smooth-damp, spring lag, subtle breathing/drift) implemented strictly as `Disposable` evaluation state.
  - Resets cleanly on Save/Load and Rollback, snaps neutrally during static timeline scrubbing, and never leaks into Save state or undermines deterministic semantic Replay.
- **Rich `Composition` Contracts & Authoring UI:**
  - Extend Phase 1's minimal `Composition` subtrees (`records/compositions/<id>.yaml`) with typed **`inputs`** (parameters bound to node transforms, visuals, materials, or `MotionTrack`s) and **`signals`** (typed events emitted outward to owning Rooms/Stages/Scenes).
  - Support authored per-instance overrides on `Composition` mounts (including viewport editing of exposed/instance overrides, lifting Phase 1's read-only constraint on Composition children where allowed by the Composition contract).
  - Focused, scrubbable `Composition` preview in `FocusedPreviewPresenter` and dedicated Composition authoring/timeline inspection UI in the Electron editor.
- **Complete Legacy Room Edit Cutover & WebGL2 Deletion (ADR `0004` Completion):**
  - Port remaining legacy flat-2D Room placement, anchor, hotspot, and marquee/selection gestures onto `ViewportEditOverlay` + `CommandBus`.
  - Delete `AUTHORING_WEBGL_RENDERER`'s Room presentation mirror (retaining minimal WebGL2 only for isolated Material preview swatches if still justified) and remove legacy `roomResolution` bridge metadata once no consumer depends on it.

**Phase 1 Seams & Existing Docs to Read Before Grilling:**
- `engine/include/noveltea/core/spatial_math.hpp` (`evaluate_transform` layered precedence) and `spatial_stage.hpp` (`Composition`, `StageDesiredState`).
- `docs/rendering/ANIMATION_AND_TWEENING.md` (`TweenService` and Twink handle/timeline notes).
- `docs/adr/0004-native-editor-viewport-authority.md` and `#661`'s realized `ViewportEditOverlay` / `CommandBus` protocol.

**Pre-Grilling Decision Frontier for Phase 2:**
1. **`MotionTrack` authoring & storage model:** Standalone `records/motions/` reusable records vs. inline tracks on `Stage`/`Composition` vs. both? How should presets and stagger be expressed cleanly for AI agents?
2. **Evaluation precedence & interaction with `FinitePresentationOperation`s:** Exact ordering and blend math (especially additive rotation via quaternion multiplication vs. Euler deltas, and whether a finite Scene move replaces or composes with a looping `MotionTrack`).
3. **Save/Rollback classification of playing `MotionTrack`s:** Which `MotionTrack`s are reconstructible from `Desired Presentation State` (e.g., active looping ambient track identity, discarding elapsed phase as `Disposable`) vs. finite one-shot operations managed by `PresentationCoordinator`?
4. **`ReactiveDriver` vocabulary & replay guardrails:** Exact v1 driver set (e.g., `pointer-parallax`, `spring`, `smooth-damp`) and strict static check preventing reactive drivers from directly gating gameplay state without semantic replay decoupling.
5. **`Composition` `inputs`/`signals` type system & instance overrides:** Reuse NovelTea's `State Shape` / `PersistableValue` types? Can a Stage mount override arbitrary child paths or only declared `inputs` + explicit instance transform?
6. **`Twink` / `TweenService` upgrade boundary:** Does `MotionTrack` evaluate pure `f(t)` directly using Twink's easing curves (making scrubbing trivial), or does it need the Twink handle improvements noted in `docs/rendering/ANIMATION_AND_TWEENING.md`?
7. **Legacy Room Edit parity bar:** Exact checklist of flat-2D Room editing tools (placement bounds, anchor handles, hotspot rect/alpha preview, marquee select) required before deleting `AUTHORING_WEBGL_RENDERER`'s Room adapter.

---

### Phase 3 — Expressive Typography (`TextEngine` Upgrades), Per-Glyph Shaders, Modern BBCode & `TextNode`

**Primary Goals:**
1. Upgrade NovelTea's engine-owned `TextEngine` to crisp, publication-grade typography across DPI scales, scripts, and dialogue effects.
2. Unify world/stage text (`TextNode`) and dialogue/UI rich text (`ActiveText`) over shared `TextStyle` definitions and per-glyph shader attributes.

**Planned Scope:**
- **`TextEngine` Typography Upgrades:**
  - Real font-family weight/italic face resolution (replacing synthetic offset bold / quad shear italic whenever real faces are supplied, keeping clean FreeType synthetic fallback when absent).
  - Physical-DPI subpixel horizontal glyph positioning for crisp kerning and non-jittery scaling.
  - FreeType SDF (or MSDF) glyph rasterization enabling resolution-independent outlines, soft drop shadows, and outer glows in the text shader without multi-pass CPU raster bloat.
- **Per-Glyph Shader Attributes:**
  - Expose per-glyph vertex/instance attributes (glyph index, visible/reveal progress `0..1`, line/cluster index, normalized glyph UV, baseline/line bounds) to text `Material` shaders.
  - Powers Ren'Py-class kinetic text effects (wave, shake, jitter, fade-in typewriter, gradient, dissolve, glitch) with zero per-glyph `PresentationCoordinator` allocations.
- **Modernized BBCode `ActiveText`:**
  - Clean, deterministic BBCode tag grammar for inline `TextStyle` spans, font/color/size overrides, reveal speed/pause cues, and shader-effect spans mapped cleanly to per-glyph attributes (preserving UTF-8 byte-offset cluster/bidi/wrapping invariants and `noveltea validate` font-coverage checks).
- **`TextNode` & `TextStyle`:**
  - Reusable authored `TextStyle` definitions (font stack, size, color, outline, shadow, glow, default text shader/material).
  - First-class `Text` attachment (`TextNode`) on `Stage Node` — rendering localized or dynamic text inside `2D Canvas` and `3D World` Stages (supporting parent transforms, `zpos`/`zzoom`, `flatten`, and `y_axis`/`full` billboards), wired into `FeatureContractGraph` so font/material assets participate in validation, packaging, mandatory readiness, and `StructuredPrefetch`.

**Phase 1–2 Seams & Existing Docs to Read Before Grilling:**
- `docs/rendering/TEXT_IMPLEMENTATION.md`, `docs/rendering/plans/ACTIVE_TEXT_FONT_RESOLVER_IMPLEMENTATION_PLAN.md`, `docs/rendering/plans/TEXT_FONT_STYLE_PLAN.md`, and `docs/rendering/plans/SHADER_MATERIAL_PLAN.md`.
- `StageAttachment` union and `FeatureContractGraph` (`engine/include/noveltea/core/spatial_stage.hpp`, `feature_contract_graph.hpp`).

**Pre-Grilling Decision Frontier for Phase 3:**
1. **Atlas & rasterization strategy:** Pure FreeType SDF vs. MSDF vs. hybrid (grayscale for tiny UI sizes, SDF for styled/scaled/3D text), and atlas memory budget for large CJK / fallback glyph sets on Web and Android.
2. **Per-glyph vertex format & shader contract:** Exact vertex attributes vs. packed uniforms so custom text `Material`s stay cross-platform (OpenGL, WebGL/GLES, Metal, D3D) and preserve text draw batching.
3. **`TextStyle` authoring & localization interaction:** Top-level `records/text-styles/` collection vs. settings-owned styles, and how locale-specific font stacks and script-specific line heights override a `TextStyle`.
4. **BBCode contract & `SCHEMA_VERSION_POLICY.md`:** Exact tag set, nesting/escaping rules, unknown-tag diagnostic policy, and atomic migration of existing `feature-lab` / rich-text fixtures.
5. **`TextNode` vs. RmlUi `LayoutSurface` boundary:** Clear authoring guidance on when to use `TextNode` (diegetic labels, kinetic titles, world signs, floating callouts) vs. `LayoutSurface` (interactive menus, forms, complex CSS boxes), plus `TextNode` typewriter reveal interaction with Skip, Rollback, and `MotionTrack` scrubbing.

---

### Phase 4 — Public Programmable `StageController` (Lua), Minigame Contracts & Headless Mock-Outcome Tests

**Primary Goals:**
1. Promote the Phase 1 `#660` internal Lua ergonomics probe into a safe, clean, public mount-owned **`StageController`** authoring API for interactive visual behaviors and VN minigames.
2. Guarantee that interactive minigames never break NovelTea's Flow determinism, Save/Load/Rollback integrity, or headless `noveltea test` CI verification.

**Planned Scope:**
- **Public Mount-Owned Lua `StageController` API:**
  - `Controller` attachment on `Stage Node` (authored in Stage/Composition YAML, referencing a project Lua script module and optional typed config/inputs).
  - Lifecycle callbacks scoped strictly to the owning `PresentationOwner` and `StageOccurrenceId`: mount, per-frame update (respecting `Gameplay` vs. `UnscaledPresentation` pause clocks), spatial pointer/keyboard input (`SpatialHitResult`), and deterministic unmount cleanup.
  - Controlled access to live `Stage Node` transient transforms/materials, transient child node spawn/removal, and stale-handle rejection on remount.
  - Strict authority separation: controller visuals are `Disposable`; permanent gameplay state changes, Flow advancement, and authoritative desired-presentation mutations commit exclusively via queued `RuntimeCommandGateway` boundary commands under an explicit `RuntimeCapabilityProfile`.
- **Typed Minigame Contracts:**
  - Declarative Flow invocation contract (inputs, typed outcomes, cancellation/abort handling, and explicit `CheckpointBoundary` / save-safety classification) so a Room or Scene can invoke an interactive Stage minigame and branch on its typed result just like a Scene or Dialogue.
  - Zero Lua VM state serialization: reloading or rolling back restores cleanly to the pre-minigame checkpoint (or an explicitly committed checkpoint state).
- **Headless Mock-Outcome Test Injection (`noveltea test`):**
  - Native CLI / runtime test hook allowing authored flow tests and automated narrative/route verification to supply deterministic mock outcomes for interactive minigames headlessly without a GPU or human player input.

**Phase 1–3 Seams & Existing Docs to Read Before Grilling:**
- `#660` internal test-only Lua ergonomics probe (actual handle ergonomics, failure modes, and lessons learned).
- `docs/architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md`, `docs/runtime/LUA_RUNTIME.md`, and `engine/include/noveltea/runtime/runtime_capabilities.hpp`.

**Pre-Grilling Decision Frontier for Phase 4:**
1. **Controller capability profile & sandbox limits:** Which `RuntimeCapabilityGroup`s are readable/writable from `StageController`? Can a controller mutate properties directly via queued commands, or only emit typed signals/outcomes to Flow?
2. **Update clock & determinism:** Variable frame `dt` vs. clamped/fixed step for physics-like minigames (e.g., cursor timing, sliding puzzles), and pause-clock policy per controller.
3. **Save/Rollback & Replay boundary during an active minigame:** Does entering an interactive minigame prohibit mid-game saving (checkpointing strictly at entry/exit boundaries), or allow explicit serializable minigame state? How does Replay record minigame completion?
4. **Transient node budget & error containment:** Per-controller caps on spawned transient nodes and structured runtime recovery if a controller Lua script throws/errors mid-frame.
5. **Headless `noveltea test` mock-outcome syntax:** Exact test-script syntax for stubbing minigame outcomes and asserting minigame inputs before returning mocked outcomes.

---

### Parallel 3D & Rich-Media Track (Can Proceed Independently After Phase 1 `#662`)

**Primary Goals:**
Expand NovelTea's hybrid 2.5D/3D and animated-character expressiveness cleanly through Phase 1's `RenderHost`, `FeatureContractGraph`, and `compiledFeatures` seams — without ever bloating core presentation or 2D-only projects.

**Planned Scope (Best Split Into Focused Specs When Prioritized):**
- **`.glb` / `.gltf` 2.0 Model Asset Pipeline & `Model` Feature Module:**
  - Native asset import/validation/packaging of static (and later skeletal) glTF 2.0 binary `.glb` assets into `AssetManager` + `FeatureContractGraph` (`compiledFeatures` gating via `spatial-3d` / `model-3d`).
  - GPU vertex/index/material preparation through `RenderHost` with full `MandatoryAssetGate` and `AssetLease<T>` safety.
- **Modular `CharacterPresentationProfile` Realization Backends:**
  - `model-3d` (skeletal 3D character poses/expressions/animations), Spine, and Live2D realizations plugged in as optional engine-layer Feature Modules underneath the existing semantic `Character` model.
- **2.5D/3D `Light` Attachments & Shadow Passes:**
  - `Light` attachment on `Stage Node` (ambient/hemisphere, directional, point, spot) inheriting node transforms.
  - Stylized VN-appropriate lighting (cel/toon, rim light, simple Lambert/Blinn-Phong or minimal glTF shading) plus optional shadow-map `Render Surface` passes scheduled through `RenderHost`'s acyclic pass DAG.
- **Particle Feature Module (bgfx):**
  - Declarative particle emitter attachment on `Stage Node` (2D and 3D rain, snow, petals, dust motes, embers) using transient GPU buffers and strictly `Disposable` simulation state (resetting cleanly on Load/Rollback, snapping neutrally on scrub).
- **3D Authoring & Editor Ergonomics:**
  - Optional 3D group `flatten` (if real authoring demand emerges), 3D camera framing shortcuts, light/frustum debug gizmos in `ViewportEditOverlay`, and `.glb` drag-and-drop asset placement.

**Phase 1 Seams to Read Before Grilling:**
- `RenderHost` (`create_color_depth_surface`, `RenderPassContext::submit_static` / `submit_transient` / `set_camera`, `RenderSurfacePool`).
- `FeatureContractGraph` and `compiledFeatures` template/package admission (`#654`, `#657`, `#658`).
- `ViewportEditOverlay` (`#661`).

**Pre-Grilling Decision Frontier for the 3D Track:**
1. **Priority order:** Which slice delivers the highest immediate VN diorama value first — static `.glb` room props/environments, stylized `Light`s + shadows, bgfx particles, or skeletal `model-3d` / Spine / Live2D characters?
2. **Shading model:** Unlit + stylized cel/rim lighting vs. a bounded glTF metallic-roughness PBR subset (and shader variant/compile-time budget across Linux, Web/GLES, and Android).
3. **Feature gating granularity:** Keep everything under `spatial-3d` or split heavier optional runtimes (`spine`, `live2d`, `model-3d-skeletal`) into separate `compiledFeatures` flags so player templates stay lean?
4. **Asset size & mobile/Web budgets:** Texture/mesh compression, glTF subset validation (rejected extensions), and memory-residency budgets on Web and Android.

---

### Phase 5 — VN Polish, Player QoL, Audio DSP & Ergonomic Authoring Shorthands

**Primary Goals:**
Complete the end-to-end commercial visual-novel player experience and smooth out high-frequency authoring ergonomics once the core spatial, motion, text, and controller layers are proven in real projects.

**Planned Scope:**
- **Cross-Save `PlayerProfileState`:**
  - Persistent per-player profile store separate from per-slot `SessionState` saves: seen-line/seen-choice tracking (enabling "Skip Seen Only"), unlocked CGs / music / endings / achievements, and persistent cross-playthrough flags.
- **Player VN QoL Runtime & UI Primitives:**
  - **Rollback ring-buffer UI:** Bounded in-memory checkpoint ring buffer allowing players to step backward smoothly through recent dialogue lines and presentation states (reconstructing all `Stage`, `MotionTrack`, `TextNode`, and audio state cleanly from desired state without mutating persistent `PlayerProfileState`).
  - **Auto-Advance, Skip (Seen / All), and Hide UI** runtime controls integrated with `ActiveText` reveal, voice-over completion, finite presentation operations, and RmlUi overlays.
- **Audio DSP Filters (`miniaudio`):**
  - Authorable, owner-scoped audio filters (low-pass muffled behind-a-door effect, simple reverb/room send, dialogue ducking) whose desired filter parameters live in authoritative desired audio state while DSP filter delay lines remain strictly `Disposable` and reconstruct cleanly on Load/Rollback.
- **Ergonomic Dialogue/Scene YAML Shorthands & Optional Legacy Cleanup:**
  - High-leverage YAML shorthands discovered from real AI-agent and human authoring across Phases 1–4 (reducing verbosity in Dialogue/Scene cues and common Stage moves without breaking canonical lowering).
  - Evaluate whether legacy Room `props` / `environments` YAML collections should be retired cleanly (per `SCHEMA_VERSION_POLICY.md`) or kept as permanent convenience lowering into `Stage Node`s.

**Pre-Grilling Decision Frontier for Phase 5:**
1. **`PlayerProfileState` storage & persistence boundaries:** File format, save-slot isolation, corruption recovery, and Web (`IndexedDB`/OPFS) + Android storage semantics.
2. **Seen-dialogue identity stability:** How seen-line hashes/IDs survive minor typo/localization edits without falsely invalidating a player's read history.
3. **Rollback ring-buffer policy:** Buffer capacity, memory ceiling, whether rolling back across a choice or minigame boundary is allowed or gated by project settings, and interaction with Rollback-unsafe Lua side effects.
4. **Audio DSP scope:** Exact filter primitives supported across Desktop, Web, and Android without heavy CPU overhead or extra third-party DSP libraries.
5. **Legacy Room YAML disposition:** Retire legacy Room `props`/`environments` YAML collections vs. retain them permanently as ergonomic sugar lowering into `Stage Node`s.

---

## Permanent Non-Goals (Always Out of Scope)

To protect NovelTea's clarity, performance, and AI-first ergonomics, the following remain permanently out of scope across all phases:

- General-purpose Entity-Component-System (ECS) architecture replacing typed VN domain semantics.
- Rigid-body / soft-body physics engines or 3D navigation meshes / pathfinding.
- Dynamic third-party native `.so` / `.dll` runtime plugin SDKs (Feature Modules are compile-time C++ modules gated by `compiledFeatures`).
- Generalized node-based visual render-graph editors (passes remain bounded, validated, declarative producer-before-consumer graphs).
- Backwards-compatibility forks or legacy format importers for the old `Cruel/NovelTea` engine.

---

## Phase Transition Checklist

At the end of every phase (starting with Phase 1 `#662`):

1. **Audit against the phase's parent spec:** Verify all permanent reference fixtures, pixel/smoke assertions, policy checks (`module-boundary-policy`, `cxx-policy`, `noveltea-schema-version-policy`, CLI link-closure), and 2D performance parity.
2. **Update this roadmap:** Mark the completed phase done, record any concrete seams or lessons learned that shifted, and tighten the next phase's pre-grilling frontier to match the actual implemented code.
3. **Close the parent spec issue** on `Cruel/nt`.
4. **Start the next phase in a fresh conversation** using the doc list at the top of this file and run `grill-with-docs` → `to-spec` → `to-tickets`.
