# Presentation, Visual Effects & Spatial Media Roadmap

**Status:** Active — succeeds the archived [Spatial Presentation Roadmap](../../archive/plans/SPATIAL_PRESENTATION_ROADMAP.md), whose completed delivery track (Phases 1–5C and 3DA–3DD) established the unified `Stage`/`Stage Node` runtime, `MotionTrack`, `ReactiveDriver`, `Composition` contracts, SDF `TextEngine`, Room–Stage continuity, Lua `Stage Controller` / `Stage Activity`, VN player loop, `miniaudio` DSP/speech reactivity, canonical sparse YAML, and glTF/PBR/skinning/morph/VRM 1.0 support.
**Last updated:** 2026-12-22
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
4. `docs/architecture/SPATIAL_STAGE_CONTRACTS.md` and `docs/rendering/OVERVIEW.md` (plus `docs/rendering/RENDERING_STACK.md`, `docs/engine/MATERIAL.md`, and `docs/engine/SHADER.md`).
5. Subsystem-specific docs noted under each spec below.

Standard loop: **`grill-with-docs` → `to-spec` → `to-tickets` → implement continuously green → update this roadmap with reality-driven adjustments → close parent spec**.

---

## Settled Baseline & Permanent Invariants

### Already Built (Do Not Re-Spec)

Verify against current code before expanding scope; these capabilities already exist on `master`:

- **Multi-sampler Materials & default linear non-Model textures:** Custom named `sampler2D` slots already route through `MaterialInterfaceResource::texture_assets` and `FeatureContractGraph`, and `texture_request_color_space()` in `engine/src/render/bgfx/bgfx_typed_asset_loader.cpp` defaults non-Model textures to `TextureColorSpace::Linear` (no `BGFX_TEXTURE_SRGB`, straight RGBA8).
- **Postprocess Materials & Stage Tone Mapping:** `ShaderRole::Postprocess` (`DesiredPostprocessEffect`, up to 4 per `world` or `full-game-viewport` scope, persisted in `SavedPostprocessEffect`) and `Stage.toneMapping` (`aces`, `reinhard`, `none`) exist today—backed by `RGBA8` `RenderHost` surfaces, with `Engine3D` shaders currently applying tone mapping and linear-to-sRGB display encoding inline per fragment (`fs_engine_3d_pbr.sc`, `fs_engine_3d_toon.sc`, `noveltea_mtoon.sc`, `fs_engine_3d_unlit.sc`).
- **2D Canvas `flatten` & `CanvasGridMesh`:** `StageNode` already supports `flatten`, `grid_mesh` (`columns` × `rows`), and `flatten_material` on `2D Canvas`.
- **Material Parameter Animation & Drivers:** `MotionProperty::MaterialParameter` (`motion_track.hpp`) and `ReactiveProperty::MaterialParameter` (`reactive_driver.hpp`) already exist alongside `PointerParallax`, `ReactiveSpring`, `ReactiveSmoothDamp`, `NoiseDrift`, and `SpeechReactive`.
- **Audio DSP & Basic Pan/Pitch:** `AudioPlaybackDesc`, `AudioTrackDesc`, and `AudioSystem::set_track_pan` already carry `pan` and `pitch`, alongside Phase 5B's `HPF → LPF → Reverb` DSP chain, voice ducking, and `Speech Signal`.

### Non-Negotiable Invariants

- **Repository policies:** Strictly uphold `docs/architecture/MODULE_BOUNDARY_POLICY.md` (zero `bgfx`/graphics dependencies in `noveltea_domain`, `noveltea_content`, `noveltea_runtime`, and backend-neutral modules), `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md` (no C++ exceptions, no compiler RTTI), `docs/architecture/SCHEMA_VERSION_POLICY.md` (single current schema version, atomic producer/consumer/fixture cutovers across `contracts.tsv`, fail-closed rejection), and the graphics-free CLI link-closure gate.
- **Single-source contracts:** New `Stage Node` attachments register in `engine/contracts/stage-node-attachments.json` (regenerating C++ and TS bindings). New Material roles and presets register in `engine/contracts/materials.json`.
- **Six-axis runtime invariance:** Every feature must uphold **Save/Load** (reconstructible strictly from authoritative `Desired Presentation State`, with **passive Save leaving live disposable simulations untouched** per ADR `0017` while Load, Rollback, Semantic Skip, remount, and static scrub reset them), **Rollback**, **Deterministic Scrub** (pure `f(t)` tracks scrub accurately; stateful/disposable simulations snap neutrally or via deterministic seeded prewarm where specified), **Semantic Skip**, **Deterministic Replay** (decoupled from `Disposable` visual offsets/simulations), and **Pause Clocks** (`Gameplay` vs. `UnscaledPresentation`).
- **Preserve ADR `0005` motion/binding semantics:** Keep the distinction between saved bindings/desired values, finite operation terminal state, and `Disposable` elapsed phase; account for `Finite Operation` and `Stage Controller` overrides in any unified evaluation order.
- **Strict 2D parity & opt-in feature gating:** Ordinary 2D projects must allocate zero unused float/HDR/depth surfaces and preserve matched-host parity against `docs/architecture/certifications/spatial-2d-baseline.md`. `tests/projects/feature-lab` remains 100% green.
- **Permanent non-goals:** No ECS replacing typed VN semantics; no rigid/soft-body physics or 3D navmesh; no dynamic `.so`/`.dll` runtime plugin SDKs; no generalized node-based visual render-graph editors; no legacy `Cruel/NovelTea` compatibility shims; no native HDR10/PQ display swapchain output or consumer HDR gain-map image formats (Ultra HDR / AVIF `tmap` / JXL) in the runtime.

---

## Active Spec Overview & Dependency Map

```mermaid
flowchart LR
    classDef next fill:#1d3557,stroke:#457b9d,stroke-width:2px,color:#ffffff
    classDef queued fill:#2b2d42,stroke:#8d99ae,stroke-dasharray: 5 5,color:#edf2f4

    COMP["<b>1. Visual Compositing &amp;<br/>Grid Deformation</b><br/>BlendMode · Masks · Clip/Blur · 2D/3D Grids"]:::next
    HDR["<b>2. Internal HDR Color Pipeline &amp;<br/>Stage-Output Postprocess</b><br/>RGBA16F · Linear→Bloom→ToneMap · Output Chains"]:::next
    GPU["<b>3. Stateful GPU Runtime</b><br/>Wave 1: Ping-Pong Pool &amp; Field Sims<br/>Wave 2: GPU Particles, LUT Curves &amp; Preview"]:::queued
    COORD["<b>4. Parameter Coordination &amp;<br/>Integrated Diorama Witness</b><br/>Composition Input Tracks · Unified Binding UI"]:::queued
    AUDIO["<b>5. 3D Positional Audio</b><br/>AudioSource · Camera Listener · Pan Tracking"]:::next

    COMP --> GPU
    HDR --> GPU
    GPU --> COORD
    COMP --> COORD
    HDR --> COORD
    AUDIO -.-> COORD
```

| Spec | Dependencies | Readiness | Core Focus |
|---|---|---|---|
| **1. Visual Compositing & Grid Deformation** | None | **Ready to grill now** | Per-drawable `BlendMode` (including translucent `Multiply` rules), explicit non-Model texture metadata, subtree clipping/masking/blur/proxy surfaces, subdivided 2D `Visual` & 3D `plane` grids + stateless vertex-deformation presets + displaced bounds/culling/normals, viewport mask/channel inspector. |
| **2. Internal HDR Color Pipeline & Stage-Output Postprocess** | None *(can run after or alongside Spec 1)* | **Ready to grill now** | Opt-in `RGBA16F` `RenderHost` surfaces, deferred linear-HDR tone mapping & display encoding (decoupled from inline 3D fragment shaders), selective pre-tonemap bloom, HDR/SDR composition boundary (`3D World` + `2D Canvas` + RmlUi), per-Stage-Output postprocess chains, strict SDR project parity. |
| **3. Stateful GPU Runtime (Field Simulations, Particles, Curves & Impulses)** | Soft dependency on **Spec 1** (`BlendMode`, linear masks) & **Spec 2** (`RenderHost` float target capabilities) | Grill once Specs 1 & 2 `RenderHost` contracts settle | **Wave 1:** Multi-substep ping-pong MRT float pool, data-output Material contract, occurrence-scoped `Simulation Surface`s, pointer-UV & spatial impulse queue, `ReactiveSpring` impulses. **Wave 2:** `particle-process` role, `Particle Emitter`, particle-compatible draw contract, standard configurable preset, inline 1D LUT curve/gradient Material params, stateful Material previewer. |
| **4. Parameter Coordination, Unified Binding & Integrated Reference Witness** | After **Specs 1–3** land their attachments | Queue as final integration spec *(numeric `Composition` input tracks can split earlier if desired)* | Motion Track channels for numeric `Composition` inputs & new attachment params, unified Editor binding control with full Authoritative/Finite/Controller/Disposable precedence, and the capstone **integrated illustrated-environment reference project** (V2 witness + reusable diorama `Composition`s). |
| **5. 3D Positional Audio (`AudioSource`)** | None *(completely independent)* | **Ready to grill anytime** | `AudioSource` `Stage Node` attachment (3D world position + active `Camera` `miniaudio` Y-up listener; stereo pan degradation on `2D Canvas`) + generalized spatial `AudioPanSource` binding on one-shots/Voice. |

> **Schema cutover coordination:** Even when specs are architecturally independent (such as **3D Positional Audio** or **Internal HDR** alongside **Visual Compositing**), serialize atomic cutovers touching `engine/contracts/stage-node-attachments.json`, `contracts.tsv`, compiled-project wire, Save File V1, or `feature-lab` under `SCHEMA_VERSION_POLICY.md`.

---

## Pre-Grilling Frontiers

### 1. Visual Compositing & Grid Deformation

**Primary Goals:**
1. Deliver core 2D/2.5D/3D compositing primitives (blending, masking, clipping, color matrix, blur, live proxy surfaces) without forcing unnecessary offscreen passes on ordinary draws.
2. Enable Live2D-style illustrated character rigs, cloth sway, and foliage deformation across both `2D Canvas` and `3D World` using subdivided grids and stateless vertex-shader Material presets with correct bounds and culling.

**Planned Scope:**
- **Zero-Pass Drawable Compositing & Explicit Mask Metadata:**
  - Per-drawable `BlendMode` (`Normal`, `Add`, `Multiply`, `Screen`) on `Visual`, `Mesh`, and future `Particle Emitter` paths, with explicit premultiplied-alpha math—including how `Multiply` behaves over translucent destinations/flattened groups (allowing a bounded intermediate pass where fixed-function blending is mathematically insufficient).
  - Explicit per-slot color-space (`linear` vs. `srgb`), alpha handling, and sampler metadata where needed on non-Model Material textures, plus lightweight Material mask parameters (`channel`, `invert`, `threshold`, `feather`) so single-node masking needs zero extra render targets.
- **Scoped Subtree Compositing & Live Proxy Surfaces:**
  - Opt-in subtree `clip_children`, declarative `AlphaMask`, built-in `ColorMatrix` color grading, and `flatten` subtree `blur` (explicitly bounded so offscreen Render Surfaces are allocated only when authored).
  - Live proxy/mirror projections sampling a `Stage Output` `Render Surface` onto another node's `Visual` or `Mesh` through `RenderHost`'s acyclic DAG.
- **Subdivided Grid Geometry & Built-In Vertex Deformation (`2D Canvas` and `3D World`):**
  - Expose `columns` × `rows` subdivision directly on `2D Canvas` `Visual`s (without requiring `flatten`) and `3D World` `plane` `Mesh`es.
  - Built-in stateless vertex-deformation Material presets (`Sway`, `Bend`, `Wave`, `Expand`, `Weighted Transform`, `Displacement Map`, `Interactive Ripple`) reading packed RGBA linear weight maps via explicit-LOD vertex fetches (`texture2DLod(..., 0.0)`) for WebGL2/GLES 3.0 parity.
  - Explicit deformation coordinate-space, conservative displaced bounds/culling/clipping, lit normal/tangent correction, and 3D shadow-casting rules so displaced curtains/hair do not pop out at viewport edges.
  - Defer a visual modifier-stack attachment and in-viewport weight painting until real authoring workflows demand a dynamic shader combiner.
- **Editor Viewport Diagnostics:**
  - Add viewport mask/channel inspection toggles (solo R/G/B/A, overlay mask, show unclipped, bypass compositing, grid wireframe toggle) to the native Editor preview toolbar.

**Existing Code Seams to Read Before Grilling:**
- `engine/src/render/bgfx/bgfx_material_binder.cpp`, `engine/src/render/bgfx/bgfx_geometry_submission.cpp`, `engine/src/render/bgfx/bgfx_world_mesh.cpp`, `engine/src/render/bgfx/bgfx_typed_asset_loader.cpp`
- `engine/src/render/bgfx/bgfx_stage_surface_executor.cpp`, `engine/src/render/bgfx/render_surface_pool.hpp`
- `engine/include/noveltea/core/spatial_stage.hpp` (`CanvasGridMesh`, `flatten`, `StageOutput`), `engine/contracts/materials.json`, `engine/contracts/stage-node-attachments.json`

**Pre-Grilling Decision Frontier:**
1. **`BlendMode` ownership & translucent `Multiply`:** Does `BlendMode` live on the Stage Node drawable/compositing block, on Material/MaterialApplication, or both? Lock exact bgfx blend states for `Normal`/`Add`/`Screen` and define the exact premultiplied math (or bounded intermediate pass) for `Multiply` over translucent flattened groups and `3D World` transparent tiers.
2. **Subtree `clip_children` / `AlphaMask` / `blur` budgets:** How does subtree masking interact with existing `2D Canvas` `flatten`, `RenderSurfacePool` capacity, and nested masked groups? Is subtree `flatten`/masking `2D Canvas`-only initially or also supported on `3D World`?
3. **Deformation coordinate spaces, bounds, culling & 3D shading:** Lock local artwork UV vs. atlas UV, local-space vs. world-space displacement, `columns × rows` caps, conservative displaced bounds padding (preventing frustum/scissor culling pop-out), lit normal/tangent recomputation, whether deformed 3D planes cast matching shadows, and confirm `Input Region` / `visual-alpha` picking stays strictly pre-deformation (authoritative neutral pose) for Replay determinism.
4. **Live proxy/mirror `Render Surface` contract:** Exact cycle prevention, resolution sizing policy (authored logical dimensions vs. viewport-relative), and input-routing policy (display-only vs. forwarded UV hits).

---

### 2. Internal HDR Color Pipeline & Stage-Output Postprocess

**Primary Goals:**
1. Decouple lighting/emissive intensity from `RGBA8` display clamping by introducing an opt-in **internal linear-HDR** rendering pipeline (`RGBA16F` scene target → pre-tonemap selective bloom → deferred tone mapping & sRGB display encoding) while keeping existing SDR projects bit-faithful and zero-overhead.
2. Support ordered `Disposable` postprocess chains on `Stage Output`s (and seamless composition with SDR `2D Canvas` artwork, RmlUi UI, and existing `DesiredPostprocessEffect`).

**Explicit Scope Boundaries:**
- **In scope:** Internal HDR rendering (`RGBA16F` target → bloom → tone map → SDR display output), plus standard 8-bit sRGB 2D VN backgrounds driving bloom via an emissive mask and scalar `emissiveStrength > 1.0`.
- **Out of scope:** Native HDR10 / PQ display swapchain output (`BGFX_RESET_HDR10`), OS display calibration UI, and consumer HDR image formats (Ultra HDR JPEG, AVIF `tmap`, PNG `cICP`, JXL). Host-side `.exr`/`.hdr` asset import is deferred to the backlog.

**Planned Scope:**
- **Generalized `RenderHost` Float Surfaces:**
  - Extend `RenderHost` / `RenderSurfacePool` beyond hardcoded `RGBA8` to support opt-in `RGBA16F` color targets with runtime capability probing (`BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER`) and graceful `RGBA8` fallback on constrained WebGL2/GLES 3.0 devices.
- **Explicit Linear-HDR Color Pipeline:**
  - Currently `fs_engine_3d_pbr.sc`, `fs_engine_3d_toon.sc`, `noveltea_mtoon.sc`, and `fs_engine_3d_unlit.sc` run `noveltea_apply_tone_mapping(...)` and `noveltea_3d_display_rgb(...)` inline inside `noveltea_3d_output(...)`.
  - Define the HDR Stage Output mode where `3D World` (and opt-in linear/emissive `2D Canvas` draws) write linear-light values (including HDR emission `> 1.0`) into the `RGBA16F` target, bloom extracts bright regions **before** tone mapping, and a single final resolve pass applies `Stage.toneMapping` (`aces` / `reinhard` / `none` for color-true anime linework) + sRGB display encoding.
  - Keep existing SDR Stages on the inline path with zero extra passes or visual drift.
- **Selective Bloom & Stage-Output Postprocess Chain:**
  - Built-in mip-chain / Kawase bloom pass (luminance threshold and/or emissive-mask driven) bleeding cleanly past cutout edges.
  - Ordered `Disposable` custom `postprocess` Material chain on `Stage Output` (unlocking heat haze, vignette, color grading, and split-compare curtains) with clean precedence alongside dynamic Scene/Lua `DesiredPostprocessEffect` (`world` / `full-game-viewport`).
- **Viewport Inspection:**
  - Add HDR/postprocess debug views (`Final`, `No-Post`, `Emissive / Bloom Buffer`) to the native Editor preview toolbar.

**Existing Code Seams to Read Before Grilling:**
- `engine/shaders/bgfx/world/fs_engine_3d_pbr.sc`, `fs_engine_3d_toon.sc`, `noveltea_mtoon.sc`, `fs_engine_3d_unlit.sc`, `noveltea_3d_lighting.sc`
- `engine/src/render/bgfx/render_host.cpp`, `engine/src/render/bgfx/render_surface_pool.hpp`, `engine/src/render/bgfx/bgfx_world_composition.cpp`
- `engine/include/noveltea/core/spatial_stage.hpp` (`StageOutput`, `ToneMapping`), `engine/include/noveltea/core/feature_state.hpp` (`DesiredPostprocessEffect`)

**Pre-Grilling Decision Frontier:**
1. **Linear-HDR vs. SDR Stage Output switch:** Is HDR opted in explicitly per `Stage` / `Stage Output` (e.g., `colorPipeline: sdr | hdr`), or automatically activated when bloom/HDR postprocess is attached? Confirm exact shader branching/uniform vs. variant strategy across `Engine3D` presets so shader compile budgets stay bounded.
2. **Mixing HDR `3D World` with SDR `2D Canvas` & RmlUi:** Define exact compositing order and color-space conversion when a `3D World` HDR Stage renders beneath a `2D Canvas` portrait Stage and Screen UI (and whether `2D Canvas` Stages can opt into linear-HDR + emissive-mask bloom for pure-2D/2.5D dioramas).
3. **`RGBA8` fallback behavior:** When a WebGL2/GLES 3.0 device lacks `RGBA16F` render-target support, how does bloom degrade (e.g., emissive-mask / soft-threshold SDR bloom vs. clean bypass with diagnostic)?
4. **`Stage Output` postprocess vs. `DesiredPostprocessEffect`:** Lock exact ordering and Save Contract impact (`sc2:` hashes remain bit-identical when Stage Output postprocess is unused).

---

### 3. Stateful GPU Runtime: Field Simulations, Particles, Curves & Tactile Impulses

**Primary Goals:**
1. Provide a single portable, programmable WebGL2-safe GPU simulation runtime (multi-substep ping-pong MRT float surfaces) backing **both** 2D spatial field PDEs (`Simulation Surface`) and custom shader-driven GPU particles (`Particle Emitter`)—with no CPU particle-shader drift and a clean upgrade seam to WebGPU compute later.
2. Give non-shader authors a first-class configurable particle preset with inline 1D curve/gradient parameters and interactive Material preview controls, while letting shader authors write custom simulation/particle behavior over raw numeric data surfaces.

**Recommended Delivery Split Within This Spec:**
- **Wave 1 (Simulation Foundation & Field PDEs):** Multi-substep ping-pong `RenderHost` pool, data-output Material contract, `simulation` role, occurrence-scoped `Simulation Surface` attachment, pointer-UV & spatial impulse queue, `ReactiveSpring` impulse kicks, stateful preview controls.
- **Wave 2 (GPU Particles & LUT Curves):** `particle-process` role, `Particle Emitter` attachment, particle-compatible draw contract, standard configurable particle preset, inline 1D LUT curve & gradient Material parameter types, emitter preview & diagnostics.

**Planned Scope:**
- **Multi-Substep Ping-Pong MRT `RenderHost` Pool & Capability Policy:**
  - Double-buffered MRT float targets (`RGBA32F` preferred, `RGBA16F` fallback, mandatory `BGFX_SAMPLER_POINT | BGFX_SAMPLER_UVW_CLAMP` on state reads).
  - Solve `render_surface_pool.hpp:238`'s `render_pass.multiple_producers` constraint for slow frames needing multiple fixed substeps (`A → B → A → B → Display`) via versioned logical surface generations or an internally ordered simulation pass, with explicit `maxSubsteps`, `prewarmSteps` budgets, and single-advance-per-tick sharing across multiple cameras/Materials.
  - Explicit capability fallback policy when a WebGL2/GLES 3.0 device supports neither `RGBA32F` nor `RGBA16F` color attachments (`EXT_color_buffer_float` / `EXT_color_buffer_half_float`): fail closed with diagnostic, optional authored fallback Material/Composition, or encoded `RGBA8` mode for selected built-in presets (no CPU implementation of arbitrary shaders).
  - Strict `Disposable` lifecycle: **passive Save leaves live simulations untouched** (ADR `0017` precedent); Load, Rollback, Semantic Skip, remount, and static scrub reset cleanly (with optional deterministic seeded `prewarmSteps` on mount).
- **First-Class Data-Output Material Contract:**
  - Explicitly distinguish raw numeric data roles (`simulation`, `particle-process`) from color roles (`docs/engine/SHADER.md:49` premultiplied RGBA): allow negative values, arbitrary W channel, replacement writes, and zero premultiplication or sRGB conversion.
- **Occurrence-Scoped Field Simulations (`simulation` Material Role + `Simulation Surface` Attachment):**
  - `Simulation Surface` attachment (valid on drawable or non-drawable container nodes) declaring `material`, `resolution`, `updateRate`, `maxSubsteps`, `prewarmSteps`, and an **occurrence-scoped** output surface name (so three mounted fountain `Composition` instances run three independent live simulations, with explicit `Composition` export and validated cross-instance dependencies where needed).
  - Engine-provided `s_prevState`, `u_simDeltaTime`, `u_simResolution`, `u_impulses[]`, plus author uniforms and linear boundary masks. Built-in shallow-water wave PDE starter preset.
- **Programmable GPU Particles (`particle-process` Role + `Particle Emitter` Attachment):**
  - No separate top-level `Particle System` record collection; multi-emitter effects compose via `Composition`s.
  - `Particle Emitter` primary drawable attachment (`2D Canvas` and `3D World`) owning `maxParticles` (`W × H`), `emitting`, `oneShot`, `localSpace`, `fixedFps`, `seed`, `prewarmSteps`, `processMaterial`, and `drawMaterial`.
  - CPU ring-buffer spawn cursor (`u_spawnWindow`) for exact rate control, one-shot bursts, and Lua `emit_burst(n)`.
  - Backend-agnostic `shaderc` contract (`nt_particle_process.sh` / `nt_particle_draw.sh`) over a 16-byte-aligned 3-`vec4` state bus (`state0..2`) with standard convention + raw-channel override freedom, author `nt_particle_spawn` / `nt_particle_step` hooks, explicit-LOD mask helpers, and static quad-pool vertex texture fetch (`texture2DLod`)—preserving a localized `RenderHost` upgrade seam to WebGPU compute later.
  - **Explicit particle-compatible draw contract:** Define the exact vertex/varying interface for particle rendering (position, rotation, scale, color, normalized lifetime, custom channels, sprite-sheet atlas frame, and compatibility rules for custom vertex shaders) rather than promising arbitrary `Engine2D`/`Engine3D` vertex shaders.
  - **Standard Configurable Particle Preset & Inline 1D Curve/Gradient Material Parameters:**
    - Ship a Godot `ParticleProcessMaterial`-class built-in preset exposing emission shapes (including mask-based emission), lifetime & random ranges, initial direction/speed/spread, gravity/acceleration/damping/turbulence, rotation/scale/color/opacity curves, sprite-sheet animation, simple collision masks (bounce/kill), and local/world space.
    - Introduce inline 1D **Curve** and **Gradient** Material parameter types with compact Inspector editors, baked to tiny 1D LUT textures for GPU sampling (scoped to Material parameters first; generalizable to bindings/audio later if needed).
- **Tactile Spatial Interaction & Impulse Plumbing:**
  - Per-node `Disposable` local pointer uniform (last ray-hit `(u, v)`, pointer velocity `(du, dv)`, press/drag state) exposed to Materials on hovered/dragged surfaces.
  - Bounded per-tick spatial impulse queue (`vec4(u, v, radius, strength)`) bound automatically to `Simulation` and `Particle Process` Materials—fed by pointer drags, Lua `Stage Controller` calls (`inject_impulse(...)`), or Scene cues.
  - Impulse kick API on `ReactiveSpring` drivers (brushing curtains/lanterns injects angular/linear velocity without hand-rolling springs in Lua).
- **Stateful Material & Emitter Preview Controls:**
  - Extend `docs/editor/preview/MATERIAL_PREVIEW_RENDERER.md` and Stage preview tooling for stateful roles with `Play` / `Pause` / `Restart` / `Step`, speed multiplier, seed, prewarm step count, debug visualization mode (e.g., height/velocity/age field), interactive `Inject Impulse`, and live resource stats (particle count, resolution, GPU memory, pass count).

**Existing Code Seams to Read Before Grilling:**
- `engine/src/render/bgfx/render_host.cpp`, `engine/src/render/bgfx/render_surface_pool.hpp` (`schedule_render_passes`), `engine/src/render/bgfx/bgfx_material_binder.cpp`
- `engine/include/noveltea/core/reactive_driver.hpp`, `engine/include/noveltea/core/spatial_stage.hpp`
- `engine/contracts/materials.json`, `engine/contracts/stage-node-attachments.json`
- `docs/engine/SHADER.md`, `docs/editor/preview/MATERIAL_PREVIEW_RENDERER.md`, `docs/adr/0010-stage-controllers-and-activities.md`

**Pre-Grilling Decision Frontier:**
1. **Multi-substep scheduler design:** Versioned logical surface generations in `schedule_render_passes` vs. an internally ordered multi-step simulation pass owned by `StageSurfaceExecutor`? Lock `maxSubsteps`, `prewarmSteps` caps, and single-advance-per-tick sharing across multiple outputs/Materials.
2. **Float-RT unavailability policy:** On WebGL2/GLES 3.0 devices lacking `EXT_color_buffer_float` and `EXT_color_buffer_half_float`, confirm exact failure/fallback behavior (diagnostic fail-closed, optional authored fallback Material/Composition, and whether built-in heightfield/particle presets offer an encoded `RGBA8` mode).
3. **Particle draw contract & `shaderc` portability:** Lock the exact particle-compatible draw contract (new `particle-draw` role vs. opt-in particle vertex mode on `Engine2D`/`Engine3D`), the 3-`vec4` `NtParticle` bus, and static validation forbidding fragment-only intrinsics (`dFdx`/`dFdy`, `gl_FragCoord`, `discard`) inside `nt_particle_spawn` / `nt_particle_step`.
4. **Occurrence-scoped surface identity & Composition exports:** Define how `Simulation Surface` outputs are addressed within a `Stage` vs. inside a mounted `Composition` instance (avoiding collisions across multiple instances while allowing explicit export to parent Materials).
5. **Static scrub & `noveltea render` determinism:** Exact policy for `Particle Emitter` and `Simulation Surface` during static `sampleTimeMs` scrubbing and headless `noveltea render` (neutral clear vs. deterministic seeded `prewarmSteps` capture).
6. **Pointer-UV & impulse routing:** Guarantee pointer hits into `Simulation Surface` / `Particle Emitter` remain strictly `Disposable` without disturbing gameplay `Input Region` arbitration, Screen UI precedence, or Replay determinism.
7. **Feature gating (`compiledFeatures`):** Decide whether ping-pong GPU simulations/particles derive a dedicated optional flag (e.g., `gpu-simulation`) for lean 2D player templates.

---

### 4. Parameter Coordination, Unified Binding & Integrated Reference Witness

**Primary Goals:**
1. Let Scenes and authors orchestrate multi-layer environments (e.g., `Rain Intensity`, `Wind`, `Neon Flicker`, `Time of Night`) through numeric `Composition` inputs without reaching into internal Stage Nodes.
2. Provide one consistent Editor parameter-binding control across transforms, Materials, compositing, deformation, emitters, simulations, and lights while preserving NovelTea's exact multi-layer evaluation precedence.
3. Certify all new visual, simulation, deformation, HDR, and spatial audio systems working together in a permanent **integrated illustrated-environment reference project**.

**Planned Scope:**
- **Expanded `MotionTrack` & `Composition` Input Targets:**
  - Allow `MotionTrack` channels (and Scene cues) to animate numeric `Composition` inputs directly, propagating through `CompositionBindings` into child Materials, deformation uniforms, `Particle Emitter` multipliers, and `Simulation Surface` parameters.
  - Add `MotionProperty` targets introduced by Specs 1–3 and 5 (compositing opacity/mask feather, emitter rate/speed multiplier, simulation parameters, `AudioSource` gain/pitch).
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

### 5. 3D Positional Audio (`AudioSource` & Spatial Audio Binding)

**Primary Goals:**
1. Attach spatialized sound sources directly to `Stage Node`s so ambience and SFX follow 3D world geometry and camera motion automatically.
2. Generalize one-shot/Voice panning so Scene/Dialogue/Lua audio cues can track or snapshot a spatial node cleanly across `3D World` and `2D Canvas`.

**Planned Scope:**
- **`AudioSource` `Stage Node` Attachment:**
  - Derives 3D world position (and optional direction cone) from the owning `Stage Node`'s evaluated `Transform` (`engine/contracts/stage-node-attachments.json` entry).
  - Uses the active `Camera` node as the default `miniaudio` right-handed Y-up listener (with optional explicit listener node override), degrading cleanly to stereo pan based on horizontal viewport position in `2D Canvas` Stages.
  - Supports attenuation model/distances, loop/bus/filter integration with Phase 5B's `miniaudio` graph (`Audio Filter` DSP + voice ducking), and optional randomized pitch jitter for natural ambient one-shots (e.g., water drips).
- **Generalized `AudioPanSource` Binding:**
  - Extend one-shot and Voice audio operations with an optional snapshot-or-tracking spatial source binding (referencing a `Stage Node` or `Character` presentation occurrence) while preserving six-axis Save/Load/Rollback/Skip invariance.

**Existing Code Seams to Read Before Grilling:**
- `engine/include/noveltea/audio/audio_system.hpp`, `engine/include/noveltea/audio/audio_backend.hpp`, `engine/include/noveltea/audio/audio_types.hpp`
- `docs/adr/0012-audio-dsp-looping-and-speech-reactivity.md`
- `engine/contracts/stage-node-attachments.json`, `engine/include/noveltea/core/spatial_stage.hpp`

**Pre-Grilling Decision Frontier:**
1. **Multi-Stage / multi-output listener arbitration:** When multiple `3D World` or `2D Canvas` Stages are mounted simultaneously, which Camera owns the `miniaudio` listener (primary viewport Stage, explicit listener override, or per-Stage spatial-to-stereo projection)?
2. **Authoritative vs. Disposable audio source state:** Which `AudioSource` properties (playing, gain, loop, clip) persist in Save File V1 vs. remain `Disposable` (like Stage Controller SFX or transient pitch jitter)?
3. **Interactive parallax panning in `2D Canvas`:** Should `AudioSource` sample the post-`ReactiveDriver` visual camera pose (so mouse parallax subtly shifts stereo pan in 2.5D dioramas) while keeping gameplay/Save state strictly decoupled?
4. **Headless / `noDevice` test parity:** Confirm deterministic spatial attenuation/panning verification through Phase 5B's existing `noDevice` PCM render test seam.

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
- **Built-in system Layout visual shell redesign** (tracked in `docs/ui/BUILT_IN_LAYOUT_AUDIT.md`).
- **Tracked engineering follow-ups:** `#817` (compiler parity discrepancy), `#839` (procedural test consolidation), `#840` (60 FPS VRM spring headroom).
