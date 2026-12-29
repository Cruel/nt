# Presentation, Visual Effects & Spatial Media Roadmap

**Status:** Active — succeeds the archived [Spatial Presentation Roadmap](../../archive/plans/SPATIAL_PRESENTATION_ROADMAP.md), whose completed delivery track (Phases 1–5C and 3DA–3DD) established the unified `Stage`/`Stage Node` runtime, `MotionTrack`, `ReactiveDriver`, `Composition` contracts, SDF `TextEngine`, Room–Stage continuity, Lua `Stage Controller` / `Stage Activity`, VN player loop, `miniaudio` DSP/speech reactivity, canonical sparse YAML, and glTF/PBR/skinning/morph/VRM 1.0 support.
**Last updated:** 2026-12-27
**Target rendering baseline:** `bgfx` across `glsl-330` (Desktop), `essl-300` (WebGL2 & Android), and `metal` (macOS/iOS). WebGPU (`renderer_webgpu.cpp` / `emdawnwebgpu`) is tracked separately in the backlog so web compatibility stays intact while preserving a clean upgrade seam for compute-backed effects later.

---

## Purpose & How to Use This Roadmap Across Sessions

This document is the active grilling and delivery handoff for NovelTea's next wave of expressive 2D/2.5D/3D presentation features: visual compositing, subdivided grid deformation, internal HDR color pipeline & Stage-Output postprocessing, programmable GPU particles & persistent field simulations, tactile spatial impulses, 3D positional audio, and unified parameter coordination.

Each upcoming **spec** is one cohesive grilling/specification boundary with its own parent GitHub issue, independently green implementation tickets (V1), and integrated certification owner (V2). **Naming rule:** planning labels in this document must never appear in engine symbols, schemas, `compiledFeatures`, CLI flags, tests, or reference fixtures—use domain-descriptive names everywhere.

### Starting a Fresh Session (`grill-with-docs`)

Before grilling any spec below, load:

1. This file (`docs/rendering/plans/PRESENTATION_ROADMAP.md`) — spec boundaries, dependency order, current code seams, and the spec's pre-grilling decision frontier.
2. `CONTEXT.md` — canonical domain glossary.
3. Core settled ADRs:
   - `docs/adr/0003-spatial-presentation-runtime.md` (unified `Stage`/`Stage Node`, four-tier state separation, `FeatureContractGraph`)
   - `docs/adr/0004-native-editor-viewport-authority.md` (native `FocusedPreviewPresenter` & `ViewportEditOverlay`)
   - `docs/adr/0005-declarative-motion-and-composition-contracts.md` (`MotionTrack`, `ReactiveDriver`, `Composition` contracts, Save/Rollback split)
   - `docs/adr/0015-world3d-lighting-materials-and-shadows.md` (`Engine3D`, `Stage.toneMapping`, shadow surfaces)
   - `docs/adr/0017-humanoid-characters-vrm-vrma-mtoon.md` (passive Save vs. Load/Rollback/scrub reset precedent for disposable simulations)
   - `docs/adr/0019-stage-node-attachment-registry-and-exclusivity.md` (single-source `engine/contracts/stage-node-attachments.json` registry)
4. `docs/architecture/SPATIAL_STAGE_CONTRACTS.md` and `docs/rendering/OVERVIEW.md` (plus `docs/rendering/RENDERER.md`, `docs/engine/MATERIAL.md`, and `docs/engine/SHADER.md`).
5. Subsystem-specific docs noted under each spec below.

Standard loop: **`grill-with-docs` → `to-spec` → `to-tickets` → implement continuously green → update this roadmap with reality-driven adjustments → close parent spec**.

---

## Settled Baseline & Permanent Invariants

### Already Built (Do Not Re-Spec)

Verify against current code before expanding scope; these capabilities already exist on `master`:

- **Multi-sampler Materials & default linear non-Model textures:** Custom named `sampler2D` slots already route through `MaterialInterfaceResource::texture_assets` and `FeatureContractGraph`, and `texture_request_color_space()` in `engine/src/render/bgfx/bgfx_typed_asset_loader.cpp` defaults non-Model textures to `TextureColorSpace::Linear` (no `BGFX_TEXTURE_SRGB`, straight RGBA8).
- **Postprocess Materials & Stage Tone Mapping:** `ShaderRole::Postprocess` (`DesiredPostprocessEffect`, up to 4 per `world` or `full-game-viewport` scope, persisted in `SavedPostprocessEffect`) and `Stage.toneMapping` (`aces`, `reinhard`, `none`) exist today—backed by `RGBA8` `RenderHost` surfaces, with lit `Engine3D` shaders currently applying tone mapping and linear-to-sRGB display encoding inline per fragment. Unlit draws bypass tone mapping.
- **`flatten` & `GridMesh`:** `StageNode` already supports `flatten` and `flatten_material` on 2D Canvas, and one `grid_mesh` (`columns` × `rows`) on a Canvas Visual, a flattened result or a World plane.
- **Material Parameter Animation & Drivers:** `MotionProperty::MaterialParameter` (`motion_track.hpp`) and `ReactiveProperty::MaterialParameter` (`reactive_driver.hpp`) already exist alongside `PointerParallax`, `ReactiveSpring`, `ReactiveSmoothDamp`, `NoiseDrift`, and `SpeechReactive`.
- **Audio DSP & Basic Pan/Pitch:** `AudioPlaybackDesc`, `AudioTrackDesc`, and `AudioSystem::set_track_pan` already carry `pan` and `pitch`, alongside Phase 5B's `HPF → LPF → Reverb` DSP chain, voice ducking, and `Speech Signal`.

### Non-Negotiable Invariants

- **Repository policies:** Strictly uphold `docs/architecture/MODULE_BOUNDARY_POLICY.md` (zero `bgfx`/graphics dependencies in `noveltea_domain`, `noveltea_content`, `noveltea_runtime`, and backend-neutral modules), `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md` (no C++ exceptions, no compiler RTTI), `docs/architecture/SCHEMA_VERSION_POLICY.md` (single current schema version, atomic producer/consumer/fixture cutovers across `contracts.tsv`, fail-closed rejection), and the graphics-free CLI link-closure gate.
- **Single-source contracts:** New `Stage Node` attachments register in `engine/contracts/stage-node-attachments.json` (regenerating C++ and TS bindings). New Material roles and presets register in `engine/contracts/materials.json`.
- **Six-axis runtime invariance:** Every feature must uphold **Save/Load** (reconstructible strictly from authoritative `Desired Presentation State`, with **passive Save leaving live disposable simulations untouched** per ADR `0017` while Load, Rollback, Semantic Skip, remount, and static scrub reset them), **Rollback**, **Deterministic Scrub** (pure `f(t)` tracks scrub accurately; stateful/disposable simulations snap neutrally or via deterministic seeded prewarm where specified), **Semantic Skip**, **Deterministic Replay** (decoupled from `Disposable` visual offsets/simulations), and **Pause Clocks** (`Gameplay` vs. `UnscaledPresentation`).
- **Preserve ADR `0005` motion/binding semantics:** Keep the distinction between saved bindings/desired values, finite operation terminal state, and `Disposable` elapsed phase; account for `Finite Operation` and `Stage Controller` overrides in any unified evaluation order.
- **Strict 2D parity & opt-in feature gating:** Ordinary 2D projects must allocate zero unused float/HDR/depth surfaces and preserve matched-host parity against `docs/build/SPATIAL_QUALIFICATION.md`. `tests/projects/feature-lab` remains 100% green.
- **Permanent non-goals:** No ECS replacing typed VN semantics; no rigid/soft-body physics or 3D navmesh; no dynamic `.so`/`.dll` runtime plugin SDKs; no generalized node-based visual render-graph editors; no legacy `Cruel/NovelTea` compatibility shims; no native HDR10/PQ display swapchain output or consumer HDR gain-map image formats (Ultra HDR / AVIF `tmap` / JXL) in the runtime.

---

## Active Spec Overview & Dependency Map

```mermaid
flowchart LR
    classDef done fill:#1b4332,stroke:#52b788,stroke-width:2px,color:#ffffff
    classDef next fill:#1d3557,stroke:#457b9d,stroke-width:2px,color:#ffffff
    classDef queued fill:#2b2d42,stroke:#8d99ae,stroke-dasharray: 5 5,color:#edf2f4

    COMP["<b>1. Visual Compositing &amp;<br/>Grid Deformation</b><br/>BlendMode · Masks · Clip/Blur · 2D/3D Grids"]:::done
    HDR["<b>2. Internal HDR Color Pipeline &amp;<br/>Stage-Output Postprocess</b><br/>RGBA16F · Linear→Bloom→ToneMap · Output Chains"]:::done
    GPU["<b>3. Stateful GPU Runtime</b><br/>Wave 1: Ping-Pong Pool &amp; Field Sims<br/>Wave 2: GPU Particles, LUT Curves &amp; Preview"]:::next
    COORD["<b>4. Parameter Coordination &amp;<br/>Integrated Diorama Witness</b><br/>Composition Input Tracks · Unified Binding UI"]:::queued
    AUDIO["<b>5. 3D Positional Audio</b><br/>AudioSource · Camera Listener · Pan Tracking"]:::done

    COMP --> GPU
    HDR --> GPU
    GPU --> COORD
    COMP --> COORD
    HDR --> COORD
    AUDIO -.-> COORD
```

| Spec | Dependencies | Readiness | Core Focus |
|---|---|---|---|
| **[1. Visual Compositing & Grid Deformation](COMPOSITING_AND_GRID_DEFORMATION.md)** | None | **Certified (#906–#924)** | Registered Compositing and Deformation attachments, explicit Canvas isolation, live Stage Outputs, shared grids, typed numeric control, native inspection overlays and a dedicated reference Project. |
| **2. Internal HDR Color Pipeline & Stage-Output Postprocess** | Coordinate shared contracts with Spec 1 | **Certified (#958–#975)** | Per-output Canvas and World HDR, Compositing emission, visible-brightness bloom, one SDR resolve, ordered Stage Output Postprocess Chains and strict SDR parity. |
| **3. Stateful GPU Runtime (Field Simulations, Particles, Curves & Impulses)** | Soft dependency on **Spec 1** (`BlendMode`, linear masks) & **Spec 2** (`RenderHost` float target capabilities) | **[Spec #1004 published](https://github.com/Cruel/nt/issues/1004) ([ADR 0026](../../adr/0026-stateful-gpu-simulations-and-particles.md))** | **Wave 1:** Dedicated ping-pong MRT float pool, 64-view Simulation band, data-output `simulation` role (`shallow-water` + `trail-fade`), occurrence-scoped `Simulation Surface`s & `CompositionContract` exports, disposable local pointer-UV, 8-slot `Spatial Impulse` queue & `ReactiveSpring` kicks. **Wave 2:** 3-`vec4` `particle-process` + `particle-draw` roles, `Particle Emitter`, standard configurable preset, inline 1D `Curve`/`Gradient` `s_paramLut` params, native stateful preview & `gpu-simulation-reference` V2 witness. |
| **4. Parameter Coordination, Unified Binding & Integrated Reference Witness** | After **Specs 1–3** land their attachments | Queue as final integration spec *(numeric `Composition` input tracks can split earlier if desired)* | Motion Track channels for numeric `Composition` inputs & new attachment params, unified Editor binding control with full Authoritative/Finite/Controller/Disposable precedence, and the capstone **integrated illustrated-environment reference project** (V2 witness + reusable diorama `Composition`s). |
| **5. 3D Positional Audio (`AudioSource`)** | None | **Certified (#991–#1003)** | Audio Source attachments, one logical Audio Listener per mounted Stage and Audio Spatial Bindings for cues. |

> **Schema cutover coordination:** Even when specs are architecturally independent (such as **3D Positional Audio** or **Internal HDR** alongside **Visual Compositing**), serialize atomic cutovers touching `engine/contracts/stage-node-attachments.json`, `contracts.tsv`, compiled-project wire, Save File V1, or `feature-lab` under `SCHEMA_VERSION_POLICY.md`.

---

## Design Handoffs and Pre-Grilling Frontiers

### 1. Visual Compositing & Grid Deformation

[Parent specification #905](https://github.com/Cruel/nt/issues/905) owns delivery and acceptance. Implementation slices [#906](https://github.com/Cruel/nt/issues/906)–[#923](https://github.com/Cruel/nt/issues/923) are delivered on `master`, and integrated V2 certification evidence is recorded on [#924](https://github.com/Cruel/nt/issues/924). The [design record](COMPOSITING_AND_GRID_DEFORMATION.md) summarizes the delivered behavior, budgets, state boundaries and acceptance witnesses; [ADR 0023](../../adr/0023-stage-node-compositing-and-grid-deformation.md) explains attachment ownership, destination-preserving Multiply and the shared sampler allocation.

- **Compositing** — one registered singleton on eligible Stage Nodes. Normal, Add, Multiply and Screen use fixed-function blending. Direct Visual Masks and Color Matrix require no extra target. Canvas subtree effects use explicit flattening, bounded Gaussian blur and child clipping. Image slots declare color and alpha interpretation separately from physical texture residency.
- **Deformation** — one registered singleton independent of Material selection. A shared grid supports Canvas Visuals, flattened results and World plane Meshes. Seven stateless behaviors share weight sampling and displaced position evaluation across eligible passes. Preserve undeformed gameplay picking and conservative visual bounds.
- **Live Stage Outputs** — display-only camera feeds and mask sources use scoped mount slots, exclusions, validated acyclic dependencies and explicit sizing. Account for producer views, scratch, leases and retained transitions together.
- **Control and acceptance** — ship typed numeric attachment channels, Composition bindings, Scene/Lua/controller control, Inspector editing and native diagnostic overlays. Keep Feature Lab as the regression baseline. Place the three permanent witnesses in `tests/projects/compositing-deformation-reference/`. [Interactive viewport handles](https://github.com/Cruel/nt/issues/925) are an independent follow-up.

**Delivery order.** [#910](https://github.com/Cruel/nt/issues/910) reserves both Canvas effect sampler slots before [#915](https://github.com/Cruel/nt/issues/915) enables deformation weights and establishes the shared typed parameter descriptors. Later behaviors register against that contract. [#920](https://github.com/Cruel/nt/issues/920) uses it for persistence and animation. The compositing and World shader checkpoints stay within [#911](https://github.com/Cruel/nt/issues/911) and [#916](https://github.com/Cruel/nt/issues/916). [#924](https://github.com/Cruel/nt/issues/924) owns integrated certification, including native inspection of the reference Project.

**Implementation entry points:**
- `engine/src/render/bgfx/bgfx_material_binder.cpp`, `engine/src/render/bgfx/bgfx_geometry_submission.cpp`, `engine/src/render/bgfx/bgfx_world_mesh.cpp`, `engine/src/render/bgfx/bgfx_typed_asset_loader.cpp`
- `engine/src/render/bgfx/bgfx_stage_surface_executor.cpp`, `engine/src/render/bgfx/render_surface_pool.hpp`
- `engine/include/noveltea/core/spatial_stage.hpp` (`GridMesh`, `flatten`, `StageOutput`), `engine/contracts/materials.json`, `engine/contracts/stage-node-attachments.json`

---

### 2. Internal HDR Color Pipeline & Stage-Output Postprocess

[Parent specification #957](https://github.com/Cruel/nt/issues/957) owns delivery and acceptance. [ADR 0024](../../adr/0024-stage-output-color-and-postprocessing.md) records the agreed Stage Output boundary, unlit color policy and distinction between authored chains and saved Postprocess Effects. Implementation (#958–#974) and integrated certification ([#975](https://github.com/Cruel/nt/issues/975)) are complete on `master`.

#### Output boundary

- Both Canvas and World Stage Outputs select `colorPipeline: sdr | hdr` independently for a viewport or Render Surface. Keep existing SDR draws on their inline path. SDR Projects without an output chain incur no extra passes, float targets or depth buffers.
- HDR uses single-sample linear RGBA16F scratch. The World MSAA option still applies to SDR. Require native 2D sampling and framebuffer support, valid dimensions and valid attachments. On unsupported hardware use SDR, bypass bloom and Compositing emission, retain the SDR postprocess chain and report the effective pipeline and reason once. Keep existing Engine3D emission on its SDR path.
- Resolve the entire HDR output, including unlit artwork, Stage Text and diegetic Layouts, through the Stage curve and sRGB encoding. Default `toneMapping` to `none` on Canvas and `aces` in World. Support `reinhard` in both. Screen UI stays outside the output.
- Run up to four ordered `postprocess` Material Applications on the resulting premultiplied SDR image. Finish before stacking, sampling as a feed or Visual Mask, or composing each transition endpoint. Preserve WorldOverlay, transition, saved world effects, GameUi and full-game-viewport effect order.
- Chain entries use literals, published Property bindings, standard facets and Material-wide precedence. Paint dimensions describe the logical frame, viewport dimensions the output raster and zoom the producing Camera. Defer direct targeting by Motion Tracks, Stage Controllers and Composition inputs.
- Each pass uses a mount-relative `gameplay` (default) or `unscaled` clock. Preserve phase across recomposition and passive Save. Reset disposable phase on Load, Rollback, Semantic Skip and remount. Scrub and CLI evaluate from epoch zero even on the first seek. Keep endpoint clocks independent.
- Omit space-specific defaults, SDR selection and empty chains from the `sc2:` projection. Hash non-default declarations. Keep unchanged Canvas hashes bit-identical when changing the internal curve default. Pure Canvas HDR requires no `spatial-3d` feature.
- Use one program per Material per target variant. Custom scene fragments default to `shaderOutput: sdr`. Inherited `sdr-and-linear-hdr` requires a renderer-owned `vec4 u_outputPipeline` in every compiled fragment variant for both Engine2D and Engine3D. Recertify fragment replacements. Reject incompatible usage during validation and admission. Custom postprocess programs remain SDR.
- Native HDR display output, OS calibration and consumer HDR image formats are out of scope. Host-side OpenEXR and Radiance HDR import stays in the backlog.

#### Compositing and emission

Decode straight sRGB artwork once. Recover straight RGB before decoding a premultiplied SDR feed or Layout Surface, then premultiply in linear light. Keep mask and weight channels numeric. HDR flattened groups and Gaussian blur intermediates stay in linear RGBA16F.

1. Apply Color Matrix to straight linear RGBA. Floor negative RGB at zero, preserve highlights and clamp alpha to [0, 1]. Keep empty pixels empty.
2. Let `C` be the **post-Color-Matrix** straight linear RGB. Compositing emission produces `C + C × mask × linearTint × strength` with unchanged alpha. A pixel still black after grading cannot emit.
3. Premultiply once. Apply group blur, Visual Mask, opacity and blending in that order. A blurred group with emission uses the shading step on the sharp image once.
4. Normal, Add and Screen use source-over alpha. Add sums RGB. Screen and Multiply clamp straight source RGB to [0, 1] before premultiplication. Multiply preserves destination coverage. Warn when either clamped mode limits authored emission. Keep existing SDR behavior.

`compositing.emission` accepts an optional image mask, an sRGB `tint` (default white) and `strength` (0–64, default 1). The mask uses a linear artwork-relative channel (`r` by default, also `g`, `b` or `a`) following deformation. No mask means 1. A declared mask is a mandatory asset.

- A missing emission block creates no parameter target and leaves the Save Contract unchanged. Preserve a declared block in the projection even if all its fields normalize to defaults. Explicit `strength: 0` hashes distinctly, adds no light and remains writable through the typed attachment parameter routes. Keep its mask ready and reserve any required group shading so animation can raise strength without changing the admitted graph.
- Extend typed Stage Parameters with opaque RGB for tint. Interpolate in linear light and support replace-only Motion Tracks and compatible Composition color inputs. Numeric strength also accepts Reactive Drivers. Reuse Scene, Lua and Stage Controller control, precedence and persistence rules.
- Allow Canvas Visuals, flattened Canvas groups, World Visuals and unmaterialed World Meshes. On a flattened Node the effect belongs to the group. Stage Text can participate through a group. Exclude Layout Surfaces, Models and Meshes with Engine3D Materials, including unlit Materials. Engine3D keeps its own emission.
- Use sampler 12 for `s_emissionMask` in engine-controlled Canvas effect programs only. Custom Engine2D programs retain stage 12. Apply the same direct custom shader restrictions as for a Visual Mask. An engine-controlled parent can process compatible custom-shaded children.
- On unmaterialed World Meshes reuse the neutral slot at stage 4 in the pass-through branch for the linear mask. Preserve the authored Engine3D sRGB emissive slot, MToon, shadows, Visual Mask and vertex sampler assignments.

#### Bloom and transparent resolve

Extract from maximum visible linear RGB after blending and before tone mapping. Use threshold 1 [0, 64], soft knee 0.5 [0, 1], intensity 0.8 [0, 16] and scatter 0.7 [0, 1]. Omitted bloom costs no filter work. An empty bloom block enables the defaults. Reject bloom on authored SDR outputs. Other bright pixels can also glow. Defer emission-only selection.

Apply the soft knee per texel before averaging. Use four dual-filter Kawase levels with rounded-up halves, normalized weights, clamped edges and scatter-weighted additive upsampling. Apply intensity once at resolve. [Spec #957](https://github.com/Cruel/nt/issues/957) defines the exact extraction formula.

For premultiplied linear scene RGB `S`, scene coverage `a`, nonnegative intensity-scaled bloom `B` and `F` applying the curve, sRGB encoding and SDR clamping, evaluate in high precision:

```text
H = F(B)
h = max(H.r, H.g, H.b)
A = a + (1 - a) × h
C = S / a  when a > 0.000001, otherwise zero
RGB = clamp(a × F(C + B) + (1 - a) × H, 0, A)
```

At resolve, the direct core of an Add draw over empty space is capped at scene coverage. Only bloom can extend coverage there. Zero-alpha premultiplied artwork supplies no RGB to extraction, though adjacent bright pixels can cast a halo there. A live alpha mask sees the finished coverage after any subsequent custom chain. See [ADR 0024](../../adr/0024-stage-output-color-and-postprocessing.md#why-halos-contribute-coverage).

#### Admission and verification

- Keep 1,024 bgfx views. Reserve 168 for native video conversion, 16 for shadows, 480 for Layout Surfaces and 96 for Stage producers. Presentation still starts at 760. Keep 24 Stage producers and 32 public leases.
- Allow 14 views per fully processed output. Render the scene, extract and downsample through four levels, upsample additively in three steps, resolve to SDR, apply up to four passes and promote. Use up to six private intermediates per producer (four half-float levels and two alternating SDR targets).
- Each Canvas output can reserve four blurred groups, at four views each or five with shading. A group Material, Color Matrix or emission calls for shading. Two endpoints each containing a fully processed World and Canvas plus four shaded groups use all 96 views. Memory and lease admission still apply independently.
- Raise the shared effect and feed working-set ceiling to 768 MiB subject to lower device limits. Charge distinct physical allocations at peak overlap, including scratch, depth, samples, padded and reduced groups, retained revisions, resize replacements and both endpoints. Count 8 bytes per RGBA16F pixel and 4 per RGBA8 pixel. Keep the idle cache and asset budgets separate. Reject over-budget candidates atomically and report demand, budget and contributors.
- Reject invalid or unbindable output passes atomically. Keep a compatible complete live image and its matching input snapshot on failure. Reserve SDR fallback for unavailable HDR capabilities. Preserve the existing global effect fallback.
- Native inspection modes are Final, No Postprocess (retain the curve), Bloom Threshold, Bloom and HDR Intensity. Show selected-output size, requested and effective pipeline, format, pass count, memory demand and fallback reason. Disable unavailable modes with a reason. Inspection leaves published feeds, masks, clocks and input untouched.
- Use a dedicated reference Project. An illustrated nighttime street exercises saturated neon, masks, deformation, flattened blur and translucent glow. A mixed World and Canvas scene combines PBR, MToon, unlit billboards, diegetic Layouts, portraits, feeds and Screen UI. A transition and fallback laboratory exercises dual HDR endpoints, custom chains, dynamic effects, forced fallback and resource diagnostics. Retain Feature Lab as the regression baseline. The integrated diorama belongs to the later Parameter Coordination effort.

**Delivery order.** [#958](https://github.com/Cruel/nt/issues/958) and [#959](https://github.com/Cruel/nt/issues/959) can start immediately while [#960](https://github.com/Cruel/nt/issues/960) waits on [#924](https://github.com/Cruel/nt/issues/924) before expanding the shared Stage view ledger and working-set ceiling. [#961](https://github.com/Cruel/nt/issues/961)–[#968](https://github.com/Cruel/nt/issues/968) deliver SDR chains, Canvas/World HDR and threshold bloom. [#969](https://github.com/Cruel/nt/issues/969)–[#971](https://github.com/Cruel/nt/issues/971) add Compositing emission, atomic Save File V1 RGB persistence and animation. [#972](https://github.com/Cruel/nt/issues/972)–[#974](https://github.com/Cruel/nt/issues/974) assemble transitions, native inspection and the dedicated reference Project, and [#975](https://github.com/Cruel/nt/issues/975) owns integrated certification.

**Implementation entry points:**
- `engine/shaders/bgfx/world/fs_engine_3d_pbr.sc`, `fs_engine_3d_toon.sc`, `noveltea_mtoon.sc`, `fs_engine_3d_unlit.sc`, `noveltea_3d_lighting.sc`
- `engine/src/render/bgfx/render_host.cpp`, `engine/src/render/bgfx/render_surface_pool.hpp`, `engine/src/render/bgfx/bgfx_world_composition.cpp`
- `engine/include/noveltea/core/spatial_stage.hpp` (`StageOutput`, `ToneMapping`), `engine/include/noveltea/core/feature_state.hpp` (`DesiredPostprocessEffect`)

---

### 3. Stateful GPU Runtime: Field Simulations, Particles, Curves & Tactile Impulses

[Parent specification #1004](https://github.com/Cruel/nt/issues/1004) owns delivery and acceptance as one cohesive specification delivered in two sequential waves (Wave 1: Simulation Foundation, Field PDEs & Tactile Impulses; Wave 2: GPU Particles, 1D Curve/Gradient LUTs & Stateful Preview) under one integrated V2 certification gate. [ADR 0026](../../adr/0026-stateful-gpu-simulations-and-particles.md) records the settled pool/view-ledger, data-output Material, sampler-ceiling, compute-ready particle bus and preview authority decisions; `CONTEXT.md` defines **Simulation Surface**, **Particle Emitter**, **Spatial Impulse** and exported `Composition Contract` surfaces. Implementation is pending.

#### Persistent ping-pong pool, view ledger and capabilities

- Add a dedicated `RenderHost`-owned 16-slot persistent MRT float pool (up to 4 attachments per slot, plus shared transient multi-substep scratch charged against the existing 768 MiB `EffectWorkingSet`), separate from the 32-slot public `RenderSurfacePool` so simulations and emitters never starve Stage feeds or shadow maps.
- Reclaim 64 views from `native_video_view_capacity` (`168 → 104`) into a dedicated pre-Stage Simulation view band within the existing 1,024-view ledger (keeping 16 shadows, 24 × 20 LayoutSurface views and 96 Stage producer views untouched). Candidate admission validates aggregate worst-case demand ($\sum \text{maxSubsteps} \le 64$ across active non-frozen occurrences; frozen outgoing transition occurrences cost 0 views and continuous mounts count once) and fails atomically on overflow.
- Preserve `complete_sample` frame atomicity: each active persistent slot keeps its last published read buffer untouched and writes its final tick output into a distinct unpublished final buffer while multi-substep intermediates ping-pong through shared transient MRT scratch storage reusable between occurrences (charging published, unpublished and transient scratch storage against the 768 MiB working set). Swap published buffers only after the entire frame's simulation and Stage passes succeed. Candidate admission allocates separate candidate slots (counted during overlap) so failed candidates leave live published buffers untouched.
- Support deterministic seeded `prewarmSteps` up to `240` (default `0`), executed in topological order on mount, restore, static `sampleTimeMs` scrub and headless `noveltea render` in bounded simulation-only chunk frames (`<= 64` views per silent `bgfx::frame()`).
- Probe float renderability and linear filterability independently without relying on `bgfx::isTextureValid` for filtering: internal state reads always use `POINT | CLAMP`; `s_paramLut` always uses `RGBA16F` (normalized `RGBA8` fallback); `Simulation Surface`s with any `filter: linear` consumer conservatively select `RGBA16F` unless an explicit backend capability signal or verified sampling probe establishes `RGBA32F` linear filtering (falling back to `POINT` with one warning only if `RGBA16F` linear filtering is unavailable). Prefer `RGBA32F` otherwise, tiering down to `RGBA16F`, and on zero-float-RT devices skip stepping with one deduplicated warning, bind a 1×1 zero texture and draw zero particles (no `RGBA8` preset branch, fallback texture schema field or CPU shader mirror).
- Document and test the explicit `RGBA16F` fallback precision envelope (`fixedFps` in `[15, 60]` Hz, particle `lifetime <= 16 s` with `<= 10%` cumulative error beyond one tick of quantization across every integer frequency in `[15, 60]` Hz using a precision-safe accumulation strategy, `localSpace: true` with per-substep displacement `> 0.5 × ULP(|coord|)`).
- Introduce no new `compiledFeatures` flag; pure `2D Canvas` usage never derives `spatial-3d` and unused projects allocate zero float targets or simulation views.

#### Data-output Material contract, `Simulation Surface` and `Composition` exports

- Add raw numeric data Material roles (`simulation` and `particle-process`) bypassing `SHADER.md`'s premultiplied-RGBA color contract: arbitrary signed/unbounded floats across `gl_FragData[0..3]`, replacement writes (`BGFX_STATE_WRITE_RGBA`), zero blending/sRGB/tone-map and mandatory `POINT | CLAMP` state reads.
- Register `Simulation Surface` as a non-drawable singleton Stage Node attachment (`2D Canvas` and `3D World`) declaring `material`, `resolution` (`16..1024` per axis), `attachmentCount` (`1..4`, default `1`), `fixedFps` (`15..120`, default `60`), `maxSubsteps` (`1..8`, default `4`), `seed` (default `0`), `prewarmSteps` (`0..240`, default `0`), `pausePolicy` (`gameplay` | `unscaled`) and optional `pointerBrush` config.
- Ship two built-in `simulation` starter presets in `engine/contracts/materials.json`: `simulation-shallow-water` (damped 2D wave heightfield + gradients + optional shoreline `boundaryMask` and micro-drops) and `simulation-trail-fade` (advect/decay trail buffer).
- Bind live simulation textures via explicit scoped overrides `{ simulationSurface: { node: "<localNodePath>", export?: "<publicSurfaceName>", attachment?: 0..3 }, filter?: "nearest" | "linear" }` (omitting `export` targets a local `Simulation Surface`; providing `export` targets a public surface on a mounted Composition instance). Validate acyclic simulation DAGs; producers finish all tick substeps first so downstream consumers observe the producer's final settled tick state (paused or `timeScale = 0` producers hold their frozen texture). Extend `CompositionContract` with declarative `surfaces` exports.

#### Tactile local pointer, `Spatial Impulse` queue and `ReactiveSpring` kicks

- Expose per-node strictly `Disposable` local pointer semantics (`engine.local_pointer` = `vec4(u, v, du, dv)` and `engine.local_pointer_state` = `vec4(hovered, pressed, dragged, valid)`) to `engine-2d`, `engine-3d`, `simulation` and `particle-process` Materials, suppressed whenever Screen UI or modal capture owns the pointer and neutral on static scrub/Replay. Derive interaction UV geometry from existing Canvas `Visual`, flattened group bounds or World `Plane` Mesh when present; require explicit `interactionBounds` (`Rect`, local XY at `z = 0` in World3D) whenever `pointerBrush` is enabled on an unbounded node (empty container or `Particle Emitter`); emit `valid = 0` for shader-only reads on unbounded nodes.
- Provide a bounded per-occurrence `Spatial Impulse` queue (max 8 impulses per tick, physically packed as `u_impulsePos[8]` = `(u, v, radius, strength)`, `u_impulseDir[8]` = `(dirX, dirY, dirZ, flags)` and `u_impulseCount`) fed by opt-in `pointerBrush`, Stage Controller Lua (`node:inject_impulse(...)`) and disposable Scene cues (`inject-stage-impulse`). Retain queued impulses across zero-substep accumulator frames (e.g. 60 Hz sim under 144 Hz render) until consumed once on substep 0 of the next actual stepping tick; drop queued impulses when paused or frozen (`timeScale = 0`).
- Add `ReactiveSpring` velocity kicks into `ReactiveFilterState::velocity` via Stage Controller Lua (`node:kick_spring(channel, impulse, driverIndex?)`), Scene `inject-stage-impulse` and opt-in `ReactiveSpring` `pointerBrush` — strictly `Disposable`, never saved, replayed or allowed to shift gameplay picking.

#### GPU particles (`Particle Emitter`, `particle-process`, `particle-draw`) and 1D LUT parameters

- Register `Particle Emitter` as a primary drawable singleton attachment (`2D Canvas` and `3D World`) owning `maxParticles` (up to `65,536` = `256×256`, default `1,024` = `32×32`), `emitting`, `oneShot`, `burstCount` (default `maxParticles`), `rate`, `localSpace`, `fixedFps` (`15..120`, default `60`), `maxSubsteps`, `seed`, `prewarmSteps`, `pausePolicy`, `processMaterial` (`particle-process`), `drawMaterial` (`particle-draw`) and CPU ring-buffer spawn cursor (`u_spawnWindow`, wrapping modulo `maxParticles` to overwrite oldest slots). `oneShot` emits `burstCount` on mount, restore or `emitting: false → true` only; explicit `emit_burst(n)` / `trigger-particle-burst` emit only the exact requested count `n` without rearming `burstCount` and still work while `emitting = false`.
- Standardize the 16-byte-aligned 3-`vec4` (`state0..2`) `NtParticle` bus (`(pos.xyz, age_sec)`, `(vel.xyz, lifetime_sec)`, `(rotation_rad, scale, seed_or_color_t, custom_or_frame)`) with compute-ready `engine:/nt_particle_process.sh` author hooks (`nt_particle_spawn` / `nt_particle_step`) and static compiler rejection of fragment-only intrinsics (`dFdx`, `dFdy`, `fwidth`, `gl_FragCoord`, `discard`).
- Add a dedicated `particle-draw` role supporting `shaderOutput: sdr | sdr-and-linear-hdr`, quad-pool vertex `texture2DLod` fetch (`s_particleState0..2`), Compositing Blend Modes, Visual Mask and built-in `particle-draw-standard` (`billboard`, `velocity-aligned`, `fixed-quad`, flipbook) plus `particle-process-standard` (point/box/circle/sphere/edge/mask emission shapes with bounded 16-probe LOD-0 rejection sampling leaving dead slots on empty/sparse masks, ranges, gravity/damping/turbulence, LUT curves over lifetime, 2D bounce/kill collision masks, `localSpace`/`worldSpace`).
- Add inline 1D `Curve` and `Gradient` types to `MaterialParameterType` (up to 16 stops each, compact Inspector editors), baked per occurrence into one shared `128 × N` `s_paramLut` strip texture (`RGBA16F` with normalized `RGBA8` fallback, `CLAMP | LINEAR`) with each parameter keeping its `vec4` uniform `(rowV, minVal, maxVal, active)`.
- Sampler stage allocation inside WebGL 2's 16-stage ceiling (reserving `s_paramLut` conditionally only when a Material declares at least one `Curve` or `Gradient`, preserving existing author stages otherwise and diagnosing collisions at compile time):
  - `simulation`: `0..3` `s_prevState0..3`, `4..14` author/simulation textures, `15` conditional `s_paramLut`.
  - `particle-process`: `0..2` `s_particleState0..2`, `3..14` author/mask/simulation textures, `15` conditional `s_paramLut`.
  - `particle-draw`: `0` `s_texColor`, `1..3` `s_particleState0..2`, `4..13` author textures, `14` `s_visualMask`, `15` conditional `s_paramLut`.
  - `engine-2d`, `active-text`, `rmlui-decorator`, `postprocess`, `hotspot-overlay`, `transition`: `12` conditional `s_paramLut` (stage 12 stays free for author samplers when no LUT parameter is declared).
  - `engine-3d`: `10` conditional `s_paramLut` on `unlit` / `pbr` / `toon` (stage 10 stays free for author samplers when no LUT parameter is declared); explicitly disabled on `engine-3d-mtoon` (which already occupies `0..15`).

#### Mutability, six-axis invariance, native preview and V2 witness

- Expose durable numeric Stage Parameters (`particleEmitter.rateScale` `[0, 16]`, `particleEmitter.speedScale` `[0, 16]`, `simulationSurface.timeScale` `[0, 4]`) through `StageParameterState`, Scene/Lua/MotionTrack/Composition/ReactiveDriver/Controller routes, and durable discrete `particleEmitter.emitting` via `set-particle-emitting`, `noveltea.stages.set_particle_emitting`, Stage/Room resolve hooks and sparse optional `particleEmitting` on Save File V1 `stageNodes` rows (omitted when absent/cleared so unchanged projects retain bit-identical `sc2:` hashes). Keep `trigger-particle-burst` / `node:emit_burst(n)` and `inject-stage-impulse` / `node:inject_impulse(...)` / `node:kick_spring(...)` strictly disposable and suppressed on Semantic Skip.
- Preserve six-axis invariance: passive Save leaves live simulations/particles untouched; Load, Rollback, Semantic Skip and remount reset cleanly (running `prewarmSteps` when active); outgoing Room transitions retain frozen last-stepped buffers until transition end while continuous mounts coast; static scrub and `noveltea render` reset to seed and run `prewarmSteps` deterministically.
- Preview `simulation`, `particle-process` and `particle-draw` exclusively via native `FocusedPreviewPresenter` (and `noveltea render material <id> --prewarm <steps>`), with Play/Pause/Restart/Step, speed (`0.25×`–`2×`), seed, prewarm, debug views (`Final`, `Raw State 0..3`, `Velocity / Age`), interactive `Inject Impulse` / `Emit Burst`, live resource stats and CMake-gated `ViewportEditOverlay` emitter gizmos.
- Certify under a dedicated permanent V2 reference Project (`tests/projects/gpu-simulation-reference/`) covering: (1) multi-instance shallow-water Composition isolation, exported surfaces, shoreline boundary masks, `simulation-trail-fade` and pointer/Lua/Scene impulses; (2) 2D masked rain + bounce/kill + flipbook + 1D LUTs and 3D HDR blooming sparks + custom `particle-process`/`particle-draw` shaders; (3) `ReactiveSpring` kicks, 6-axis invariance, `prewarmSteps` determinism, Room transition retention, forced `RGBA16F` envelope & forced zero-float-RT fallback, and 16-slot/64-view/768 MiB budget diagnostics. Retain `tests/projects/feature-lab` as the regression baseline.

**Delivery order.** Wave 1 starts with [#1005](https://github.com/Cruel/nt/issues/1005) (persistent MRT pool, 64-view band, atomicity and float tiers) and [#1006](https://github.com/Cruel/nt/issues/1006) (`simulation` role and starter presets) in parallel, converging in [#1007](https://github.com/Cruel/nt/issues/1007) (`Simulation Surface` attachment and lifecycle). [#1008](https://github.com/Cruel/nt/issues/1008) (Composition exports and DAG) and [#1009](https://github.com/Cruel/nt/issues/1009) (local pointer-UV, Spatial Impulses and `ReactiveSpring` kicks) run in parallel after #1007, followed by [#1010](https://github.com/Cruel/nt/issues/1010) (native preview, transport UI and CLI prewarm) and [#1011](https://github.com/Cruel/nt/issues/1011) (Wave 1 Editor authoring). Wave 2 runs [#1012](https://github.com/Cruel/nt/issues/1012) (1D Curve/Gradient `s_paramLut` + Inspector editors) → [#1013](https://github.com/Cruel/nt/issues/1013) (`particle-process`/`particle-draw` roles and standard presets) → [#1014](https://github.com/Cruel/nt/issues/1014) (`Particle Emitter`, spawning, half-float envelope and 2D/3D GPU rendering), fanning out into [#1015](https://github.com/Cruel/nt/issues/1015) (durable controls, Save V1 `particleEmitting`, Motion Tracks and burst APIs) and [#1016](https://github.com/Cruel/nt/issues/1016) (particle native preview, CLI and gizmos), with [#1017](https://github.com/Cruel/nt/issues/1017) (Wave 2 Editor authoring) after #1015. [#1018](https://github.com/Cruel/nt/issues/1018) owns V2 certification across all thirteen implementation tickets.

**Implementation entry points:**
- `engine/src/render/bgfx/render_host.cpp`, `engine/src/render/bgfx/bgfx_renderer_internal.hpp`, `engine/src/render/bgfx/bgfx_stage_surface_executor.cpp`, `engine/src/render/bgfx/bgfx_material_binder.cpp`
- `engine/include/noveltea/core/reactive_driver.hpp`, `engine/include/noveltea/core/spatial_stage.hpp`, `engine/include/noveltea/core/composition_contract.hpp`, `engine/include/noveltea/core/stage_parameter.hpp`
- `engine/contracts/materials.json`, `engine/contracts/stage-node-attachments.json`, `engine/contracts/stage-controller-api.json`
- `tools/editor_tool/shader_compiler.cpp`, `engine/src/host/focused_preview_presenter.cpp`, `apps/editor_preview/viewport_edit_bridge.cpp`

---

### 4. Parameter Coordination, Unified Binding & Integrated Reference Witness

**Primary Goals:**
1. Let Scenes and authors orchestrate multi-layer environments (e.g., `Rain Intensity`, `Wind`, `Neon Flicker`, `Time of Night`) through numeric `Composition` inputs without reaching into internal Stage Nodes.
2. Provide one consistent Editor parameter-binding control across transforms, Materials, compositing, deformation, emitters, simulations, and lights while preserving NovelTea's exact multi-layer evaluation precedence.
3. Certify all new visual, simulation, deformation, HDR, and spatial audio systems working together in a permanent **integrated illustrated-environment reference project**.

**Planned Scope:**
- **Expanded `MotionTrack` & `Composition` Input Targets:**
  - Allow `MotionTrack` channels (and Scene cues) to animate numeric `Composition` inputs directly, propagating through `CompositionBindings` into child Materials, Compositing and Deformation parameters, `Particle Emitter` multipliers, and `Simulation Surface` parameters.
  - Reuse the typed Compositing and Deformation targets delivered by Spec 1, Audio Source gain and pitch from Spec 5, and direct `particleEmitter.rateScale` / `particleEmitter.speedScale` / `simulationSurface.timeScale` targets from Spec 3 (#1004). Focus Spec 4 on numeric `Composition` input tracks, binding response mapping and unified Inspector binding controls.
- **Unified Parameter Binding Control & Evaluation Precedence:**
  - Consistent per-parameter Inspector menu (`Set Value`, `Bind Composition Input`, `Bind Property`, `Add Motion Track`, `Add Reactive Driver`, `Reset Override`) showing only type- and domain-compatible sources.
  - Preserve ADR `0005`'s exact separation of saved bindings/desired values, finite operation terminal state, and `Disposable` elapsed phase across the full evaluation order:
    1. **Authored Base** (attachment/Material default)
    2. **Authoritative Desired / Bound Layer** (`Property` / `Composition Input` / Desired Override)
    3. **Seekable & Finite Layer** (`Motion Track (replace)` → `Finite Operation` → `Motion Track (additive)`)
    4. **Disposable Runtime Layer** (`Stage Controller` disposable overrides → `Reactive Driver` offsets — runtime-only, neutral on static scrub and gameplay picking, never leaking into authoritative state or discrete `Composition` Signals)
- **Integrated Illustrated-Environment Reference Project (V2 Capstone Witness):**
  - Build a permanent reference fixture with independently authored artwork exercising layered parallax, deformed character & hanging fabric, masked rain & steam, interactive lanterns, shallow-water puddle simulation, selective HDR bloom, spatial ambience, and `Composition`-input weather presets.
  - Verify cross-system invariants: zero dry-region mask leakage, deformation bounds/culling stability, passive-Save preservation vs. Load/Rollback/scrub simulation resets, multi-instance `Composition` simulation isolation, native vs. WebGL2/WASM preview parity, and GPU surface/memory budgets.
  - House composed diorama effects (rainy alley, wet reflections, hanging lanterns, steam, neon flicker) as reusable `Composition`s in the reference project/examples rather than bloating `engine/contracts/materials.json` with scene-specific presets.

**Existing Code Seams to Read Before Grilling:**
- `engine/include/noveltea/core/motion_track.hpp`, `engine/include/noveltea/core/reactive_driver.hpp`, `engine/include/noveltea/core/composition_contract.hpp`
- `docs/adr/0005-declarative-motion-and-composition-contracts.md`, `docs/adr/0010-stage-controllers-and-activities.md`, `docs/adr/0019-stage-node-attachment-registry-and-exclusivity.md`

**Pre-Grilling Decision Frontier:**
1. **Response mapping on `CompositionBindings`:** Should numeric bindings support inline linear scale/offset/clamp (and optionally Spec 3's 1D curve response) so one `Wind` input drives curtains, lanterns, and rain at different scales without Lua?
2. **Simultaneous binding + Motion Track conflict rules:** Define exact precedence and diagnostics when a parameter has both a `Composition` input binding and a `MotionTrack` channel (`Replace` vs. `Additive`).
3. **Unified Inspector widget scope & live scrubbing:** Lock v1 supported parameter types (`float`, `vec2`/`vec3`, `color`, `bool`) and how live transient viewport scrubbing behaves on bound vs. literal parameters.

---

### 5. 3D Positional Audio (`AudioSource` & Audio Spatial Binding)

[Parent specification #988](https://github.com/Cruel/nt/issues/988) owns delivery and acceptance. [ADR 0025](../../adr/0025-stage-local-spatial-audio.md) records why each mounted Stage has its own logical Audio Listener, why live sound follows Reactive Drivers and how attached playback avoids duplicate saved ownership. Implementation (#991–#1001, #1003) and integrated V2 certification ([#1002](https://github.com/Cruel/nt/issues/1002)) are complete on `master`.

#### Authoring contract

Use `audioSource` on a Stage Node, `audioListener` on a Stage and `spatialBinding` on a cue. Use these nested fields wherever acoustic settings occur in YAML, compiled wire, Save File V1 and documentation. Keep Lua argument names in snake_case.

| Record | Fields |
| --- | --- |
| `audioSource` | `asset`, `playback`, `purpose`, `playing`, `gain`, `pitch`, `loopRange`, `minIntervalMs`, `maxIntervalMs`, `pitchJitter`, `pausePolicy`, `mode`, `attenuation`, `cone`, as applicable |
| `spatialBinding` | Selector `kind` and its target fields, optional `mode`, `sampling`, `attenuation` and `cone` |
| `attenuation` | `model`, `minDistance`, `maxDistance`, optional `silenceDistance`, `rolloff` |
| `cone` | `innerDegrees`, `outerDegrees`, `outerGain` |

A binding takes only the target's evaluated pose. Its acoustic settings are independent of any attached Audio Source. Defer acoustic preset records.

| Playback | World default | Canvas | Sampling default |
| --- | --- | --- | --- |
| Attached source | `spatial` | `pan` | Track its own Node |
| Bound Sound Effect | `spatial` | `pan` | Snapshot |
| Bound Ambience | `spatial` | `pan` | Snapshot for one-shots, track for desired loops |
| Bound Voice | `pan` | `pan` | Track |
| Bound Music | `pan` | `pan` | Snapshot for one-shots, track for desired loops |

Allow explicit World mode selection. Canvas preserves stereo and uses pan even for a reusable Composition with spatial settings. Show inactive World settings in the Inspector. Treat `pan: 0` as neutral. Reject attenuation or cones with explicit `pan` and nonzero numeric pan with `spatial`, even on Canvas. Reject spatial bindings on UI Sound and on stop or fade-out commands. Unbound audio retains its existing stereo behavior.

#### Audio Sources and commands

- Register one non-drawable Audio Source per eligible Node in Canvas and World. Allow primary drawables and Nodes inside Compositions. Exclude the Composition mount itself. Use child Nodes for additional sources.
- Allow `ambience` and `sound-effect`. Default loops and intervals to Ambience and one-shots to Sound Effect. Inherit bus filters, ducking eligibility and player volume. Keep Music and Voice on existing audio paths, exclude UI Sound and defer per-Node filter targets.
- Use `playing` for `loop` and `interval` only (default true), `loopRange` for loops only and disposable triggers for `one-shot` only. Default attachment `pausePolicy` to `gameplay` and allow `unscaled`. Awaited cues stay on the existing audio operation path.
- For `interval`, wait one random delay on mount, enable or reconstruction, then draw the next delay after each completion. Require integer milliseconds with `1 ≤ minIntervalMs ≤ maxIntervalMs ≤ 86,400,000`. Use the attachment clock for both timing and playback. Disabling fades out the voice and discards the timer. Keep timers and occurrence-local RNG disposable, independent of gameplay RNG. Defer immediate first fire.
- Keep `StageDesiredState` transform-only. Store `gain` and `pitch` in `StageParameterState` and discrete `playing` and `loopRange` overrides in a sibling `StageAudioState` map keyed by `StageNodeKey`. Persist the latter through `SavedStageAudioState` as an optional `audioPlayback` member on the same Save File V1 `stageNodes` row. Omit cleared fields and omit `audioPlayback` when empty. Passive Save leaves playback untouched. Load and Rollback reconstruct desired playback without cursors, one-shots or jitter.
- Expose `audioSource.gain` [0, 1] and `audioSource.pitch` [0.25, 4], both default 1, through typed Stage Parameters, including Composition bindings, Motion Tracks, Scene and Lua commands, Stage Controllers and Reactive Drivers. Add live `AudioSystem::set_track_pitch` and `AudioBackend::set_pitch`.
- Allow `pitchJitter` in [0, 12] semitones (default 0) on one-shots and intervals only. Sample uniformly from **[−pitchJitter, +pitchJitter]** once per firing. Hold that offset as the evaluated pitch changes and clamp `evaluatedPitch × 2^(jitter/12)` to [0.25, 4] before playback.

| Scene step | Gameplay Lua | Effect |
| --- | --- | --- |
| `set-stage-audio-playing` | `noveltea.stages.set_audio_playing` | Durable loop or interval enablement |
| `set-stage-audio-loop-range` | `noveltea.stages.set_audio_loop_range` | Durable loop range selection |
| `trigger-stage-audio` | `noveltea.stages.trigger_audio` | Disposable one-shot |
| `set-stage-parameters` | `noveltea.stages.set_parameters` | Gain and pitch |

Use existing Stage command addressing and authority checks. Keep playing and loop range discrete. Allow Boolean Composition inputs for playing, numeric inputs for gain and pitch, and statically enumerable audio Asset inputs for clip selection. Controllers can trigger scoped one-shots and apply disposable parameter overrides. They cannot persist playback changes or replace clips. Preserve private Composition boundaries.

#### Resolution and clearing

Expose `noveltea.stage_presentation.set_audio_playing` and `set_audio_loop_range` to [pure Stage and Room resolve hooks](../../architecture/WORLD_AND_ROOM_PRESENTATION_SPEC.md#the-resolve-hook), including slot-qualified Room overloads. Admit only public Stage-owned paths within draft scope. Reject ambiguous targets, private Composition descendants and mismatched playback modes, including clearing attempts. Playing applies to loops and intervals, loop range only to loops. Hooks cannot trigger playback, acquire leases, advance timers or sample RNG.

Resolve in this order.

1. Authored declaration and Composition inputs.
2. Stage draft.
3. Room draft.
4. Durable desired overrides.
5. Disposable realization after successful publication.

Preserve cursors and interval phase on unchanged refresh. On failure preserve the previous publication. To clear a durable override, require explicit `null` in Scene commands or `nil` in Lua and omit the cleared field from Save. Check Lua argument presence with `lua_gettop` before converting nil. Require at least two arguments for path/value and three for slot/path/value or stage ID/path/value, excluding any method receiver. Omission is an error.

Clearing reveals the resolved declaration. An explicit `inherit` instead selects the physical Asset's markers, `full` selects the whole file and `{ startMs, endMs }` selects a range. Apply [ADR 0012](../../adr/0012-audio-dsp-looping-and-speech-reactivity.md) for live range changes, including post-admission priming and block-boundary replacement.

#### Audio Spatial Bindings

Support Scene, Dialogue, Lua audio calls and Stage Controller `ctx:play_sfx`. Select the target independently of the audio instance's lifetime owner.

| Selector | Identity and origin |
| --- | --- |
| `stage-node` | Require `slotId` and structured `address` (`compositionInstances`, `terminal`). Use the optional `owner` rules below. Use the transformed pivot. Respect public paths. Controllers may use scoped generation-checked handles, including eligible transient Nodes, for disposable cues. |
| `scene-actor` | Owning Scene occurrence and actor `slotId`. Use the evaluated placement origin. |
| `character-presentation` | Exact `ActorPresentationKey`, including Room cast and scoped occurrences. Use the evaluated placement origin. Reject ambiguous Character searches. |
| `room-anchor` | `room` and `anchorId`. Use the transformed bounds center in the owning mount, including continuous Room aliases. |

For both `DialogueVoiceCue` and `DialogueSoundEffectCue`, an omitted `owner` on a `stage-node` binding defaults to `active-room`. Dialogue retains ownership of playback. Resolve the target in the Room active at admission without searching other scopes.

For other Stage Node bindings, omitted `owner` uses the declaration's applicable presentation owner. Select the Scene invocation with `invocation`, a Session mount with `runtime-session`, the Room at admission with `active-room`, or a named Room with `owner: room` and an explicit `room` reference. Never search unrelated scopes. Normalize continuous mount aliases. For a Session-owned desired loop, capture `active-room` as the durable `RoomId`, never the visit instance. Leaving that Room makes the binding dormant until a later visit to the same Room. Reject bindings whose target identity cannot survive for the desired loop's lifetime. Scene-owned loops can still track their own actor slots.

- Resolve against the latest committed presentation revision at admission, including earlier same-frame commands. Reuse a matching live sample or refresh poses without advancing clocks, Controllers or Reactive Drivers again. Capture before asynchronous preparation. Test same-frame movement with delayed audio preparation.
- Fail a missing causal target before creating a wait. Drop a missing disposable cue with a diagnostic. A valid target on an inaudible Stage proceeds silently. Preserve completion, waits, Speech Signal and ducking.
- A `snapshot` freezes the Stage-space source pose. A `track` binding follows that occurrence. Both keep the listener live. If the source disappears, hold its last pose. If the Stage unmounts, hold the last listener-relative mix until the admitted transient ends. Never rebind a transient.
- Independently owned Music and Ambience loops persist only `track` bindings to reconstructible targets. Allow creation and restoration directly into dormancy when a valid target in the compiled closure is unmounted. Release the voice and lease while dormant and reconstruct on remount. Reject invalid, ambiguous or out-of-closure references.

#### Listening and acoustic calculation

Choose the first visible viewport Camera in authored order. A Render Surface Camera never implicitly listens. An explicit listener must be a permanent, addressable Stage-owned Node outside private Composition internals. Borrow the first visible viewport lens or the Stage default for projected pan. Reject invalid declarations. If the explicit listener becomes unavailable, silence the mount and deduplicate the diagnostic.

With no listener, advance mounted playback at zero spatial gain, including loop phase, interval timing and one-shot completion. Gameplay pause still freezes gameplay-clock playback. Node visibility, opacity and culling do not mute audio. Release attached realization on unmount subject to transition retention.

Sample final live poses after Reactive Drivers once, with no effect on picking, Replay, Save or static scrub. Use right-handed Y-up metres and local −Z forward. Ignore scale and visual billboarding for acoustic orientation and keep ranges in metres.

Compute both target gains in one pure C++ evaluator in `noveltea_domain`. Let x be listener-relative horizontal displacement, d the source distance and z the forward depth, positive in front.

- **Pan** uses the full [−1, 1] range. Canvas projects with live zoom and parallax. Orthographic Cameras always project. For perspective let `R = max(nearClip, 0.25 m)` and `directionalX = x / max(d, R)`. At `z ≤ 0` use directionalX without projecting. At `z ≥ nearClip` use clamped projected X. In between use `lerp(directionalX, clamp(projectedX, −1, 1), smoothstep(0, nearClip, z))`. Clamp **before** blending. Add numeric pan and clamp the sum to [−1, 1].
- **Spatial** uses `pan = 0.8 × x / max(d, minDistance)` in [−0.8, 0.8]. Only this mode applies distance, cone and cutoff gains.
- **Balance** uses `leftGain = min(1, 1 − pan)` and `rightGain = min(1, 1 + pan)`. Multiply both by distance gain × tapered cone gain × cutoff gain × Stage audibility × transition gain. Center balance is unity in both channels.

Require `0 < minDistance < maxDistance ≤ 100,000 m` (defaults 1 and 100 m) and rolloff [0, 16] (default 1). Let `D = clamp(d, minDistance, maxDistance)` and `r = D / minDistance`.

| Distance model | Gain |
| --- | --- |
| `inverse` (default) | `1 / (1 + rolloff × (r − 1))` |
| `linear` | `clamp(1 − rolloff × (D − minDistance) / (maxDistance − minDistance), 0, 1)` |
| `exponential` | `r ^ (−rolloff)` |

Rolloff 0 preserves cone processing without distance loss. Optional finite `silenceDistance > maxDistance` adds the multiplier `1 − t²(3 − 2t)` with `t = clamp((d − maxDistance) / (silenceDistance − maxDistance), 0, 1)`. Warn for redundant cutoffs with linear rolloff ≥ 1.

Label cones as **full opening angles** with `0° ≤ innerDegrees ≤ outerDegrees ≤ 360°` (both default 360°, omnidirectional) and `outerGain` in [0, 1] (default 0). Spot Lights use **half-angles** below 90°. Compare the angle from source forward to the listener against half each opening. Use unity inside, outer gain outside and linear interpolation in angle between them. Equal angles give a hard boundary. At coincidence return unity without normalizing a zero vector. Otherwise use `lerp(1, angularGain, smoothstep(0, minDistance, d))`.

#### Realization and residency

- Set `engine_config.channels = 2` everywhere and let miniaudio convert to device output. Keep `MA_SOUND_FLAG_NO_SPATIALIZATION`. Exclude Doppler and defer HRTF, occlusion and acoustic zones.
- Route prepared stereo through the optional Voice RMS meter, then the allocation-free `(L + R) × 0.5` data source wrapper for spatial playback only, pitch resampling, stereo gain ramp, instance filters, purpose bus filters, ducking, player volume and master output. Share stereo preparation, streaming and leases.
- Initialize both gains before sample zero, including numeric pan. Publish the pair atomically without audio-thread locks or allocations. Ramp linearly over 5 ms of actual mixer frames (240 frames at 48 kHz), independent of pitch. Retarget from instantaneous gains without restarting unchanged ramps. Preserve the ramp when attaching or clearing instance filters.
- Introduce no new `compiledFeatures` flag. Pure Canvas2D audio usage must not derive `spatial-3d`, including when a reusable Composition carries inactive World acoustic settings. World Stages retain their existing `spatial-3d` requirement.
- Include all statically enumerable choices and purpose-aware locale variants in `FeatureContractGraph`. Prepare effective mounted clips, including triggerable one-shots and intervals, through `MandatoryAssetGate`. Keep unselected alternatives out of mandatory residency. Preserve Controller allowlists. Account for decoded and streamed memory, including overlap. Exclude arbitrary runtime Asset swaps.
- Prepare a changed Composition selection before publication. Restart a loop with a de-click crossfade, give an interval a fresh delay and let an admitted one-shot finish on its original clip. Preserve phase for unchanged logical Assets. Apply [ADR 0012](../../adr/0012-audio-dsp-looping-and-speech-reactivity.md) for locale replacement and loop marker validation.

#### Transitions and budgets

- Use eased visual progress p. For Dissolve and Material, weight outgoing and incoming by `cos(πp/2)` and `sin(πp/2)`. A shared continuous source keeps one cursor at transition gain 1. For Fade through color use `max(1 − 2p, 0)` and `max(2p − 1, 0)`, or `abs(1 − 2p)` on the shared source. If a frame crosses the midpoint, ramp to zero before rising. This silence applies to the transitioning dry signal. Preserve independent tracks and reverb tails.
- Cut and Skip settle immediately with de-click protection. Camera blend and track follow one continuous mix. Preserve independent Music and Ambience command fades. Only after Room commit retain outgoing voices, leases and snapshot poses including the listener. Never rerun outgoing Controllers. Release retention at transition end. Keep it separate from `begin_replacement` and `finish_replacement(false)` so failed candidates leave live playback untouched.
- Limit active attached voices to 32 across mounts and 64 during transition overlap. Count muted playback and count shared continuous sources once. Exclude retiring de-click tails, independent operations and causal Voice. Preserve the separate limit of 16 SFX per Controller owner. Test mandatory demand first and reject over-budget mandatory loops atomically. Disposable occupancy must never veto admission. At publication retire the minimum necessary disposable voices, oldest admission first with durable occurrence identity breaking ties. Reschedule interrupted intervals normally. Drop excess disposable firings with a deduplicated diagnostic and reschedule intervals without backlog. Never steal by distance.
- Retrigger a one-shot in a single slot with a 5 ms crossfade. Bound retirement to one tail per slot and coalesce further triggers to the latest pending request during that window. Budget physical resources for tails separately.

During Semantic Skip apply durable commands to their final state, suppress intermediate realization and attachment triggers, and discard pending timers and jitter. On settlement keep surviving unchanged continuous loops, reconstruct newly required loops, schedule fresh interval delays and settle transitions with de-click protection. Preserve independent causal audio Skip policies. Static scrub remains silent and deterministic.

#### Cutover and verification

- Replace Audio Pan Source with Audio Spatial Binding atomically across the glossary, authoring, compiled wire, Save File V1, fixtures, readers and tests. Rename both `panSource` fields in [Sound Desk](../../../tests/projects/feature-lab/records/scenes/sound-desk.yaml). Verify unchanged bindings retain their `sc2:` hashes in native and TypeScript unit tests.
- Add the authored spatial listening station directly to [Feature Lab](../../../tests/projects/feature-lab/README.md), including its catalog entry and semantic Test. Demonstrate a moving fountain, directional radio, randomized drips, listener crossing, speaking character, viewport and explicit listeners, silent feed-only Stage, shared Room transitions and Canvas comparison. Keep [#653 parity](../../build/SPATIAL_QUALIFICATION.md) on its pinned baseline tree and the integrated illustrated diorama in Spec 4.
- Offer **Audition Audio** in focused native previews with authored or workspace Camera, per-source audition and solo, one-shot trigger, interval restart and read-only distance, effective mode, pan, target gains, cone attenuation and playback state. Silence on close, loss of audition ownership, scrub or return to Edit. Keep audition isolated from gameplay and saved authoring data. Edit and CLI capture default to silence. Defer a standalone mixer, waveform editor and acoustic simulation workspace.
- Use CMake-gated `ViewportEditOverlay` for World range rings, cones, source markers, listener orientation and Canvas pan and framing indicators. Exclude these tools from players.
- Preserve six-axis runtime invariance. Use domain tests and deterministic `noDevice` 48 kHz stereo PCM to verify initial numeric pan (currently missed in `MiniaudioBackend::play()`), motion, smoothing at different pitches, filter rewiring, transitions, retrigger bounds, 32/64 budgets, restoration and failed replacement. Include manual listening and V2 Web/WASM smoke, streaming memory and CPU checks at the voice limits.

**Delivery order.** [#991](https://github.com/Cruel/nt/issues/991) (mixer) and [#992](https://github.com/Cruel/nt/issues/992) (binding cutover) can start together. [#993](https://github.com/Cruel/nt/issues/993) adds listeners, then [#994](https://github.com/Cruel/nt/issues/994) adds Scene and Dialogue selectors. [#995](https://github.com/Cruel/nt/issues/995) covers desired loops and Lua in parallel with [#996](https://github.com/Cruel/nt/issues/996)–[#998](https://github.com/Cruel/nt/issues/998) for attached playback. [#999](https://github.com/Cruel/nt/issues/999) brings both paths together for transitions and Skip, followed by [#1001](https://github.com/Cruel/nt/issues/1001) in Feature Lab. [#1000](https://github.com/Cruel/nt/issues/1000) can start preview work after #998. [#1002](https://github.com/Cruel/nt/issues/1002) owns V2 certification across all eleven tickets.

**Implementation entry points**
- `engine/include/noveltea/audio/audio_system.hpp`, `engine/include/noveltea/audio/audio_backend.hpp`, `engine/include/noveltea/audio/audio_types.hpp`
- `docs/adr/0012-audio-dsp-looping-and-speech-reactivity.md`
- `engine/contracts/stage-node-attachments.json`, `engine/include/noveltea/core/spatial_stage.hpp`

---

## Backlog & Separately Scheduled Specs

Tracked here so nothing from the archived roadmap or adjacent discussions is lost, without cluttering active grilling sessions:

### Rendering, Backend & Rich-Media Backlog
- **WebGPU Backend (`bgfx` `renderer_webgpu.cpp` / `emdawnwebgpu`) & Optional Compute Upgrade:** Track as a standalone platform/backend ticket once `bgfx`'s Emscripten WebGPU path (`emdawnwebgpu` swapchain resize, `bgfx::readTexture`, `rmlui-bgfx` validation) and browser coverage mature. Once `BGFX_CAPS_COMPUTE` is available across target platforms, the 3-`vec4` `NtParticle` contract allows adding an opt-in compute particle backend (unlocking GPU scatter sub-emitters, atomic append counters, indirect draw culling, and particle-to-particle flocking/collisions) without rewriting existing ping-pong shaders.
- **Host-Side `.exr` / `.hdr` Asset Import:** Optional build-time conversion of linear OpenEXR / Radiance HDR assets (e.g., Blender-rendered HDR backgrounds, skyboxes, or IBL probes) to `RGBA16F` / KTX2 if 3D authoring demand emerges (keeping consumer HDR gain-map formats out of the runtime).
- **Shared Texture Compression:** Per-image `lossless` vs. compressed policy, `texturec` preview caching, and direct KTX upload shared across 2D artwork and prepared 3D Model textures.
- **Spine & Live2D Character Presentation Backends:** Optional compile-time engine-layer Feature Modules underneath the existing polymorphic `Character Presentation Profile` (`compiledFeatures`-gated).
- **Offline Single-Image → 2.5D Stage Prep Tooling:** Out-of-runtime CLI / `noveltea-gen` helper for monocular depth slicing, edge-bleed cutout extraction, background disocclusion inpainting, linear RGB mask packing, and emitting perspective-locked `(d - z) / d` 3D World Stage YAML (never linked into the C++ runtime).
- **`ShaderRole::RmlUiFilter`:** Already reserved in `MaterialRole`; implement bounded RmlUi layer filter effects when needed.
- **3D & Diegetic Polish:** Authored logical pixel dimensions for diegetic `LayoutSurface`s (replacing current `full_viewport` allocation), optional `3D World` group `flatten`, and general `Stage Node` parenting to `Model Node`s.

### Gameplay, Accessibility, UI & Engineering Debt Backlog
- **Inventory drag-and-drop onto Room-claimed `Drop Surface`s:** RmlUi/Host drag gesture, hover-valid preview, and drop dispatch over the existing explicit UV/slot `move_interactable` Drop contract.
- **Screen-reader integration & image alt text:** Backend-neutral announcement stream, image alt text metadata, Web ARIA live region, and native OS accessibility bridges (AT-SPI, UIA, NSAccessibility, Android TalkBack).
- **Planar walkable-region / 2D-XZ collision slide helpers** (deferred from Phase 4).
- **Diegetic in-world `Render Surface` interactive `Stage Activity` input forwarding** and bare `Composition` activity launches (deferred from Phase 4).
- **Built-in system Layout visual shell redesign** (tracked in `docs/archive/reports/BUILT_IN_LAYOUT_AUDIT.md`).
- **Tracked engineering follow-ups:** `#817` (compiler parity discrepancy), `#839` (procedural test consolidation), `#840` (60 FPS VRM spring headroom).

<!-- not-in-repo: renderer_webgpu.cpp tests/projects/gpu-simulation-reference/ -->
