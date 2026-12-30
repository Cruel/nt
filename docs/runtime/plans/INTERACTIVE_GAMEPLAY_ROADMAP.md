# Interactive Gameplay, Camera, Speech & 3D Exploration Roadmap

**Status:** Active (Planned — next wave after the [Presentation Roadmap](../../rendering/plans/PRESENTATION_ROADMAP.md), which stays active until its remaining review passes finish and it is archived into `docs/archive/plans/`).
**Last updated:** 2026-12-30
**Target genres & use cases:** Visual novels plus 2.5D/3D *Phoenix Wright*-style courtroom & investigation games, *Myst*-style point-and-click adventures, and *Danganronpa* / *Hotel Dusk: Room 215* hybrid 3D exploration and trial sequences.

---

## Purpose & How to Use This Roadmap Across Sessions

This document is the active grilling and delivery handoff for NovelTea's next wave of interactive gameplay and 3D authoring primitives: same-Stage camera choreography and direct Stage transform easing, spatial `Stage Controller` primitives with generalized kinematic collision and a two-way Controller ↔ RmlUi HUD channel, interactive Dialogue interrupts with audio-synced speech/lip-sync and expressive VRM avatar controls, and 3D/point-and-click UI/world bridge polish.

**Guiding principle — primitives over genre hardcoding:** Not every genre mechanic needs to be a first-class engine feature if Lua scripts can build it cleanly. Prioritize small, orthogonal, deterministic engine primitives that unlock custom gameplay in `Stage Controller` and RmlUi without violating NovelTea's save, rollback, replay, or module-boundary contracts.

Each **spec** below is one cohesive grilling/specification boundary with its own parent GitHub issue, independently green implementation tickets (V1), and integrated certification owner (V2). **Naming rule:** planning labels in this document must never appear in engine symbols, schemas, `compiledFeatures`, CLI flags, tests, or reference fixtures—use domain-descriptive names everywhere.

### Starting a Fresh Session (`grill-with-docs`)

Before grilling any spec below, load:

1. This file (`docs/runtime/plans/INTERACTIVE_GAMEPLAY_ROADMAP.md`) — spec boundaries, dependency order, current code seams, and the spec's pre-grilling decision frontier.
2. `CONTEXT.md` — canonical domain glossary.
3. Core settled ADRs:
   - `docs/adr/0003-spatial-presentation-runtime.md` (unified `Stage`/`Stage Node`, four-tier state separation, `FeatureContractGraph`)
   - `docs/adr/0005-declarative-motion-and-composition-contracts.md` (`MotionTrack`, `ReactiveDriver`, `Composition` contracts, Save/Rollback split)
   - `docs/adr/0008-room-stage-ownership-continuity-and-spatial-interaction.md` (Room–Stage ownership, `continuous` Stages, `Drop Surface`, picking)
   - `docs/adr/0010-stage-controllers-and-activities.md` (`Stage Controller` ambient batching vs. read-only modal `Stage Activity` authority, overlay input arbitration)
   - `docs/adr/0011-player-profile-rollback-and-vn-player-loop.md` (Rollback, Auto/Skip, Input Actions, Dialogue Window)
   - `docs/adr/0017-humanoid-characters-vrm-vrma-mtoon.md` (VRM 1.0, VRMA, bounded IK/gaze, 120 Hz spring bones, passive Save vs. Load/Rollback/scrub reset)
   - `docs/adr/0019-stage-node-attachment-registry-and-exclusivity.md` (single-source `engine/contracts/stage-node-attachments.json` registry)
   - `docs/adr/0027-animated-composition-inputs-and-ambient-motion-entries.md` (commit-on-start eased updates, named Ambient Motion Entries, inline-first Motion Track editing)
4. Subsystem-specific docs noted under each spec below.

Standard loop: **`grill-with-docs` → `to-spec` → `to-tickets` → implement continuously green → update this roadmap with reality-driven adjustments → close parent spec**.

---

## Settled Baseline & Permanent Invariants

### Already Built (Do Not Re-Spec)

Verify against current code before expanding scope; these capabilities already exist on `master`:

- **Unified 2D/2.5D/3D Stage & Rendering Stack:** Canvas2D and World3D Stages, PBR/Toon/MToon/Unlit `Engine3D`, shadows, Compositing & Grid Deformation, Internal HDR & Stage-Output Postprocess, Stateful GPU Field Simulations & Particles, 1D Curve/Gradient LUTs, and 3D Positional Audio (`AudioSource` & `Audio Spatial Binding`).
- **Inline-First Motion Tracks & Parameter Coordination:** Named Ambient Motion Entries (up to 8 per Node referencing inline or catalog tracks), Response Mapping on Composition Inputs, commit-and-ease `set-composition-inputs` / `noveltea.stages.set_inputs(_and_wait)`, unified Inspector parameter menus with one-step **Animate** (Pulse/Flicker/Sway), flat-lane key editing, and Record mode (`#1021` / ADR `0027`).
- **Humanoid VRM 1.0, Gaze, Blinking & Secondary Motion:** Prepared glTF/VRM 1.0 with sparse CPU morph blending (currently capped at `model_limits::morph_targets = 64`), VRM expressions (`morphTargetBinds`, `materialColorBinds`, `textureTransformBinds`, `overrideBlink`/`overrideLookAt`/`overrideMouth`), bounded chest/neck/head IK aim + VRM `bone`/`expression` eye look-at (`none`, `activeCamera`, `worldPoint`, `stageNode`, `anchor`, disposable `pointer`), 120 Hz Verlet `VRMC_springBone` hair/cape/cloth physics with body colliders and wind, and `interval` / `random-range` automatic blinking.
- **Dialogue Semantic Cues & Room/Hotspot Mechanics:** Positioned Dialogue cues (`speaker-expression`, `stage`, `media`, `gesture`, `voice`, `sound-effect`, `audio-filter`, `model-playback`, `camera`), per-locale cue offset placement in Localization, Room/Feature/Verb/Interaction/Inventory semantics, `Input Region` polygons/masks/highlights, `Drop Surface`s, `Stage Controller`s, and modal `Stage Activity` (`run-stage-activity`).

### Non-Negotiable Invariants

- **Repository policies:** Strictly uphold `docs/architecture/MODULE_BOUNDARY_POLICY.md` (zero `bgfx`/SDL/RmlUi/Lua dependencies in `noveltea_domain`, `noveltea_content`, `noveltea_runtime`), `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md` (no C++ exceptions, no compiler RTTI), `docs/architecture/SCHEMA_VERSION_POLICY.md` (single current schema version, atomic producer/consumer/fixture cutovers across `contracts.tsv`, fail-closed rejection), and the graphics-free CLI link-closure gate.
- **Single-source contracts:** New `Stage Node` attachments register in `engine/contracts/stage-node-attachments.json`; Lua, Controller, and RmlUi surfaces stay synchronized with `engine/contracts/lua-api.json`, `engine/contracts/stage-controller-api.json`, and `engine/contracts/rmlui-data-model.json`.
- **Six-axis runtime invariance:** Every feature must uphold **Save/Load** (authoritative reconstruction strictly from `SessionState` / `Desired Presentation State`, with passive Save leaving live disposable state untouched), **Rollback**, **Deterministic Scrub**, **Semantic Skip**, **Deterministic Replay** (decoupled from `Disposable` visual smoothing, HUD streams, and pointer deltas), and **Pause Clocks** (`Gameplay` vs. `UnscaledPresentation`).
- **Host-prepared heavy media:** Heavy ML/audio/model pre-processing (such as forced text alignment or audio-to-viseme analysis) stays strictly on the author's host tooling (`tools/` or optional ComfyUI workflows) producing small, deterministic, zero-dependency prepared artifacts for Desktop, Web/WASM, and Android players.
- **Strict 2D parity & opt-in cost:** Ordinary 2D VN projects incur zero unused 3D/collision/viseme allocations or per-frame overhead. `tests/projects/feature-lab` remains 100% green.
- **Permanent non-goals:** No ECS replacing typed VN semantics; no rigid-body or soft-body dynamics physics engine (`VRMC_springBone` already covers avatar hair/capes); no 3D navmesh; no dynamic `.so`/`.dll` runtime plugin SDKs; no generalized node-based visual scripting editors; no legacy `Cruel/NovelTea` compatibility shims.

---

## Active Spec Overview & Dependency Map

```mermaid
flowchart LR
    classDef queued fill:#2b2d42,stroke:#8d99ae,stroke-dasharray: 5 5,color:#edf2f4

    CAM["<b>1. Same-Stage Cameras &amp;<br/>Direct Transform/FOV Easing</b><br/>set-stage-camera · Eased Transform/LookAt"]:::queued
    SPATIAL["<b>2. Spatial Controller, Kinematic<br/>Collider, 3D Input &amp; HUD Channel</b><br/>World Queries · move_and_slide · Two-Way RmlUi"]:::queued
    DLG["<b>3A. Interactive Dialogue &amp;<br/>Audio-Synced ActiveText</b><br/>Interrupts · Anchors · [say] · Blips · Timing"]:::queued
    AVATAR["<b>3B. Stylized 15-Viseme Lip-Sync<br/>&amp; Expressive Avatar Polish</b><br/>256 Morphs · 15-Viseme · Mouth Ducking · Twink"]:::queued
    BRIDGE["<b>4. 3D &amp; Point-and-Click<br/>UI/World Bridge</b><br/>RmlUi Surface Feeds · Bone Sockets · Layout Size · D&amp;D"]:::queued

    SPATIAL -.-> BRIDGE
    DLG -. "shared Voice playhead<br/>&amp; sidecar seam" .- AVATAR
```

| Spec | Dependencies | Readiness | Core Focus |
|---|---|---|---|
| **1. Same-Stage Camera Choreography & Direct Stage Transform/FOV Easing** | None | Pre-grilling | Durable same-Stage camera switching & blending (`set-stage-camera`), durable commit-and-ease transforms / `lookAt` / FOV / zoom reusing ADR `0027` semantics, and rotation/FOV in pure `stage_presentation` resolve hooks. |
| **2. Spatial Controller Primitives, Kinematic `Collider`, 3D Input & Two-Way Controller ↔ RmlUi Channel** | None | Pre-grilling | World-space queries & projection (`world_position`/`rotation`/`matrix`, `world_to_screen`, `screen_to_ray`, `pick_at`), generalized `Collider` attachment + stateless `move_and_slide` / `overlap` / `raycast`, pointer lock & analog gamepad axes, and a two-way strictly `Disposable` data/event channel between `Stage Controller`s and RmlUi Layouts. |
| **3A. Interactive Dialogue & Audio-Synced ActiveText** | None *(shares Voice playhead & prepared sidecar seam with **3B**)* | Ready to grill | Mid-line Dialogue interrupts & testimony navigation; inline cue placement ergonomics & `[say=...]` phonetic tag; optional `[0, 1]` expression cue weight; ActiveText reveal audio blips; prepared audio-to-text reveal timing track playback + waveform adjustment & canonical track import. |
| **3B. Stylized 15-Viseme Lip-Sync & Expressive Avatar Polish** | None *(shares Voice playhead & prepared sidecar seam with **3A**)* | Ready to grill | `model_limits::morph_targets` `64 → 256`; canonical 15-viseme / VRM-5 prepared lip-sync with decoupled zero-AI MFCC generator, manual waveform editor & Character audio preview; Expression ↔ 15-viseme resting-mouth ducking; Twink-backed `Disposable` expression/gaze smoothing; customizable gaze weights, eye-only offsets & blink presets/triggers. |
| **4. 3D / Point-and-Click Ergonomics & UI/World Bridge** | Soft dependency on **Spec 2** (shared pointer/input conventions) | Pre-grilling *(modular — may grill as one spec or split per slice)* | Live `SurfaceOutput` embeds inside RmlUi + diegetic `Render Surface` pointer UV input forwarding; `Model Node` bone sockets; authored logical pixel dimensions for `LayoutSurface`; Inventory drag-and-drop onto Room-claimed `Drop Surface`s. |

> **Schema cutover coordination:** Even though Specs 1, 2, 3A, and 3B are architecturally independent, serialize atomic cutovers touching `engine/contracts/stage-node-attachments.json`, `contracts.tsv`, compiled-project wire, Save File V1, or `feature-lab` under `SCHEMA_VERSION_POLICY.md`. When grilling **3A** and **3B** back-to-back, pass the first spec's proposed ADR into the second session so the shared Voice playhead timestamp (`RuntimeAudioAdapter`) and prepared Audio Asset sidecar convention align cleanly.

---

## Pre-Grilling Design Handoffs & Decision Frontiers

### 1. Same-Stage Camera Choreography & Direct Stage Transform/FOV Easing

**Primary Goals:**
1. Switch and smoothly blend between multiple authored Cameras on the **same mounted Stage** without faking Room transitions or authoring $N^2$ pairwise `MotionTrack`s (supporting *Phoenix Wright* multi-camera courtrooms, *Danganronpa* circular trials, and *The Room* / *Myst* viewpoint shifts inside a single Room).
2. Let Scenes, Dialogue cues, and gameplay Lua move, rotate, zoom, change FOV, or aim (`lookAt`) top-level Stage Nodes and Cameras directly—instantly or eased from the currently displayed pose—with full Save, Rollback, and Semantic Skip fidelity.
3. Close the parity gap in pure `stage_presentation` resolve hooks (which currently expose `set_node_position` but not rotation, scale, zoom, or FOV).

**Planned Scope:**
- **Durable Same-Stage Camera Selection (`set-stage-camera`):**
  - Target an output on a mounted Stage by presentation owner, mount slot, and output selector, switching its active Camera node via `cut` or finite `blend` (duration, easing, clock, skippable, await).
  - Persist desired active camera overrides sparsely on Save File V1 (omitted when unchanged so `sc2:` hashes stay bit-identical for projects that do not use it).
  - Reuse ADR `0027`'s commit-on-start pattern: desired state commits the target Camera immediately while `StageTransitionBackend` / `PresentationCoordinator` interpolates pose and lens visually from the currently displayed camera; passive Save leaves the blend running, while Load, Rollback, and Semantic Skip settle cleanly on the target Camera.
- **Direct Stage Node Transform, Lens & `lookAt` Control:**
  - Add Scene step + Dialogue cue + `noveltea.stages.*` Lua APIs (`set_transform`, `set_camera_lens`, and waiting variants where yielding is allowed) for durable instant or eased updates to position, rotation (or `lookAt` target node/world point), scale, camera zoom, and camera FOV.
  - Extend pure `noveltea.stage_presentation` resolve hooks with rotation, scale, zoom, FOV, and active-camera selection.

**Existing Code Seams to Read Before Grilling:**
- `docs/adr/0027-animated-composition-inputs-and-ambient-motion-entries.md` (commit-on-start easing & per-channel replacement precedent)
- `docs/architecture/SPATIAL_STAGE_CONTRACTS.md`, `docs/rendering/PRESENTATION_STATE_AND_TRANSITION_SPEC.md`
- `engine/include/noveltea/core/spatial_stage.hpp` (`StageOutput`, `StageDesiredState`, `MountedStage`), `engine/include/noveltea/core/feature_state.hpp`, `engine/include/noveltea/core/presentation_operation_contracts.hpp`
- `engine/src/stage_transition.cpp`, `engine/src/stage_presentation.cpp`, `engine/src/runtime/runtime_executor.cpp`, `engine/src/script/lua/bind_runtime_capabilities.cpp`

**Pre-Grilling Decision Frontier:**
1. **Output addressing & cross-projection blends:** How should `set-stage-camera` address an output when a Stage has multiple viewports/surfaces (explicit output ID vs. default primary viewport), and what happens if a blend crosses `Perspective3D` ↔ `Orthographic3D` (snap to cut with diagnostic vs. matrix blend)?
2. **Audio Listener & picking during camera blends:** Does the Stage's implicit `Audio Listener` follow the visually blended camera pose, and does gameplay picking follow the authoritative target camera (matching ADR `0005`/`0010`) or suppress during awaited blends?
3. **Interaction with `MotionTrack` & `stage-motion`:** Lock exact replacement/precedence when an eased `set-stage-transform` targets a node that also carries an ambient or finite `stage-motion` track (including partial channel updates, e.g., easing only `rotation` while `position` stays untouched).
4. **Dialogue cue scope:** Confirm whether `set-stage-camera` (or a lightweight camera cut/blend cue) should be exposed directly in Dialogue's cue vocabulary alongside `shake`/`punch`/`flash` so courtroom camera cuts can happen mid-sentence cleanly.

---

### 2. Spatial Controller Primitives, Kinematic `Collider`, 3D Input & Two-Way Controller ↔ RmlUi Channel

**Primary Goals:**
1. Give `Stage Controller` Lua the missing spatial math, projection, and picking primitives needed to script 3D evidence examination, 3D levers/dials, crosshair inspection, and floating 3D prompts without engine hardcoding.
2. Replace dedicated "walkable regions" with a general, lightweight, deterministic **kinematic `Collider` attachment + spatial queries** (`move_and_slide`, `overlap`, `raycast`) that covers *Danganronpa* / *Hotel Dusk* corridor exploration and *Myst* ray interactions without introducing a rigid-body physics engine.
3. Add 3D-ready host inputs (relative mouse / pointer lock and analog gamepad axes).
4. Add a **two-way strictly `Disposable` data & event channel** between `Stage Controller`s (both Ambient and modal `Stage Activity`) and RmlUi Layouts—unlocking live minimaps, 3D evidence inspection HUDs, floating interaction prompts, and stylized RmlUi overlays over 3D Stages without polluting `SessionState` or breaking modal Activity read-only authority.

**Planned Scope:**
- **World-Space & Projection Primitives in `Stage Controller`:**
  - `ControllerNode`: `world_position()`, `world_rotation()`, `world_matrix()`, and `look_at(target, up?)` helper.
  - `ControllerContext`: `world_to_screen(vec3, output?)`, `screen_to_ray(x, y, output?)`, and `pick_at(x, y, output?)` (testing admitted `Input Region`s at an arbitrary reticle position, not just the OS mouse pointer).
- **Generalized Kinematic `Collider` Attachment & Stateless Queries:**
  - Register `collider` in `engine/contracts/stage-node-attachments.json` (valid on 2D Canvas and 3D World Stage Nodes) with `role` (`solid` | `trigger`), collision `layers` bitmask, and analytic shapes (`box`, `sphere`, `cylinder`/`capsule`, 2D/XZ `polygon`, with optional boundary/inverted-polygon containment for room perimeters).
  - Pure, stateless, deterministic C++ query functions in `noveltea_domain` exposed to `Stage Controller`:
    - `ctx:move_and_slide(origin, delta, radius, layerMask?)` (wall-sliding kinematic sweep with contact normals & hit node/tag info)
    - `ctx:overlap_point / overlap_sphere / overlap_box(...)` (trigger volumes, proximity prompts, floor-material zones)
    - `ctx:raycast(origin, dir, maxDistance, layerMask?)` (first-person inspection, line-of-sight, 3D drag planes)
  - Zero hidden physics state; shapes read the Stage's evaluated transforms. Edit-only `ViewportEditOverlay` wireframe gizmos in the Stage Editor.
- **3D Host Input (Pointer Lock & Analog Gamepad Axes):**
  - Controller-scoped relative mouse / pointer lock (`dx, dy` deltas in `on_pointer_move`, auto-released on `Escape`, focus loss, modal UI, or unmount, with Web/Emscripten pointer-lock compatibility).
  - Analog gamepad stick & trigger axes exposed via `HostInputRouter` and `StageController` (`ctx.input:analog_axis(...)` with deadzone handling), preserving existing digital action bindings.
- **Two-Way Disposable `Stage Controller` ↔ RmlUi Channel:**
  - **Controller → RmlUi:** A controller publishes transient structured values (`ctx:set_hud_value(key, value)` / `ctx:patch_hud(table)` scoped to its mount slot or active `Stage Activity`) projected into RmlUi's `noveltea` data model at presentation frame rate—zero `SessionState` mutation, zero Save/Replay bloat, works inside read-only modal `Stage Activity` controllers.
  - **RmlUi → Controller:** Mounted Gameplay / Activity-overlay Layouts dispatch typed disposable UI events directly to a target controller (`Game.ui.send_stage_event(...)`), handled by an optional `on_ui_event(ctx, name, payload)` controller export. Authoritative story outcomes still flow strictly through `ctx:finish` / `ctx:cancel` / `emit_signal` / Ambient batches per ADR `0010`.

**Existing Code Seams to Read Before Grilling:**
- `docs/adr/0010-stage-controllers-and-activities.md`, `docs/ui/RMLUI_RUNTIME_UI.md`, `docs/ui/LAYOUT_MOUNTS.md`
- `engine/contracts/stage-controller-api.json`, `engine/contracts/stage-node-attachments.json`, `engine/contracts/rmlui-data-model.json`
- `engine/src/script/lua/bind_stage_controller.cpp`, `engine/src/host/stage_controller_host.cpp`, `engine/src/host/host_input_router.cpp`
- `engine/include/noveltea/core/spatial_stage.hpp`, `engine/include/noveltea/core/spatial_math.hpp`
- `engine/src/ui/rmlui/runtime_ui.cpp`, `engine/src/ui/rmlui/runtime_ui_data_model.cpp`, `engine/src/ui/rmlui/rmlui_host.cpp`

**Pre-Grilling Decision Frontier:**
1. **`Collider` shape scope & 2D vs. 3D:** Should v1 `move_and_slide` be planar 2D/XZ (circle/capsule vs. boxes & polygons, covering *Danganronpa* / *Hotel Dusk* / *Myst* cleanly) or full 3D sphere/capsule vs. oriented boxes from day one? Should `VRMC_springBone` optionally read Stage `Collider`s (e.g., capes resting on chairs/floors) now or as a follow-up?
2. **Two-way Controller ↔ RmlUi contract & typing:** Should the disposable HUD channel be an explicitly declared contract on the Stage/Activity/Layout (validated statically like `CompositionContract`, enabling clean Editor preview mocking) or an open typed-value map (using `PersistableValue`/scalar/array shapes without project-level declarations)? Also settle whether pure-RmlUi Layouts without a `Stage Controller` need an opt-in `on_tick(dt)` hook or if real-time loops should stay exclusively in `Stage Controller`.
3. **Pointer lock lifecycle & Web parity:** Define exact interaction between controller pointer lock, `HostInputRouter` priority, `Escape` handling (`escapeBehavior`), and browser pointer-lock user-gesture requirements on Web/WASM.
4. **Transient colliders & picking alignment:** Can `Stage Controller` spawn transient colliders (bounded by `maxTransientNodes`), and should `ctx:raycast` optionally query `Input Region`s and `Collider`s through separate flags or separate functions?

---

### 3A. Interactive Dialogue & Audio-Synced ActiveText

**Primary Goals:**
1. Support interactive non-linear conversations natively inside `Dialogue`—such as *Phoenix Wright* Cross-Examinations (Press, Present Evidence from Court Record, Previous/Next Statement)—without abandoning `Dialogue`'s cue timeline, `speakerSync`, and authoring tools.
2. Improve mid-line authoring/localization ergonomics and add a phonetic override tag ready for script-first ComfyUI TTS and forced-alignment workflows.
3. Make both **unvoiced** and **voiced** text reveal feel tightly paced: classic typewriter speech blips for unvoiced lines, and **prepared audio-to-text reveal timing tracks** so ActiveText reveal, `[fx=...]` glyph shaders, and mid-line cues sync tightly to live Voice playback (whether human-recorded or ComfyUI-generated).
4. Keep authoring **expression-first** (no parallel runtime "emotion" concept) while allowing optional continuous `[0, 1]` expression cue weights so both hand-authored lines and future host-side SER-to-Expression tools can express subtle or blended intensities cleanly.

**Planned Scope:**
- **Mid-Line Dialogue Interrupts & Non-Linear Statement Navigation:**
  - Allow a Dialogue or Sequence block to accept declared **line interrupts** (from a mounted Layout Signal or semantic `Input Action`, carrying optional typed payload such as a presented Interactable ID) while suspended on a Line, routing to a target block or `handoff` without corrupting cursor/history/Rollback invariants.
  - Optional statement navigation hooks (e.g., stepping back/forward across a Sequence's lines for testimony loops).
- **Inline Cue Placement Ergonomics, `[say=...]` Phonetic Tag & Weighted Expression Cues:**
  - Evaluate lightweight inline cue anchors (e.g., `[@id]` referencing structured payloads in `cues:`) to eliminate fragile numeric code-point offset counting in YAML and Localization while preserving single-source cue payloads and static `FeatureContractGraph` validation.
  - Add an ActiveText phonetic override tag (e.g., `[say=...]...[/say]`) that renders inner display text normally, strips cleanly in `TextLog`/display, and exposes a canonical `extract_spoken_text()` projection for future ComfyUI TTS workflows and transcript-assisted forced alignment.
  - Add an optional `weight` (`0.0–1.0`, default `1.0`) field on `speaker-expression` cues (and expression overrides) so VRM/3D expression intensities can be authored directly and targeted by future host-side SER-to-Expression tools without adding a second emotion taxonomy to the engine.
- **ActiveText Speech Blips & Prepared Audio-Synced Text Reveal:**
  - Lightweight reveal audio blip profile (Character / Text Style: audio asset, grapheme cadence, pitch jitter, skip whitespace/punctuation, auto-mute during pauses, Skip, or active Voice audio).
  - Optional host-prepared **Reveal Timing Track** (sparse `(graphemeIndex, timeMs)` checkpoints per localized Voice clip + line) so `ActiveTextPlayback` tracks the live Voice playhead (`RuntimeAudioAdapter`) when paired audio exists—landing text reveals, `[fx=...]` glyph shaders, and mid-line cues on the voice actor's delivery, while falling back cleanly to markup pacing when unvoiced or instant-revealed.
  - Zero-AI baseline + optional external alignment boundary: manual timing-marker placement/adjustment on the waveform lane in the Editor + a canonical CLI/Editor import path for externally produced timing tracks (e.g., optional ComfyUI workflows or Apache-2.0 local ONNX aligners such as `Cis-Labs/omniasr-ctc-300m-forced-aligner` or `Qwen/Qwen3-ForcedAligner-0.6B`—never non-commercial `CC-BY-NC` MMS-FA checkpoints).

**Existing Code Seams to Read Before Grilling:**
- `docs/engine/DIALOGUE.md`, `docs/rendering/ACTIVE_TEXT.md`, `docs/runtime/AUDIO_PLAYBACK.md`, `docs/editor/LOCALIZATION.md`
- `editor/src/shared/project-schema/authoring-dialogues.ts`, `editor/src/shared/project-schema/dialogue-cue-markup.ts`
- `engine/src/runtime/runtime_executor_dialogue.cpp`, `engine/src/runtime/flow_executor_dialogue.cpp`
- `engine/include/noveltea/active_text_playback.hpp`, `engine/src/active_text_playback.cpp`, `engine/src/core/rich_text.cpp`, `engine/src/ui/rmlui/active_text_presenter.cpp`
- `engine/src/runtime_audio_adapter.cpp`

**Pre-Grilling Decision Frontier:**
1. **Dialogue interrupts & Rollback/Skip:** Exact checkpoint/rollback rules when interrupting mid-line or navigating backward through testimony lines, and how `showOnce`, seen-tracking, and uncrossed mid-line cues behave on re-visit.
2. **Inline cue anchors & cross-locale ordering:** Exact anchor syntax (and whether old numeric `offset` authoring retires atomically), plus whether translated locales must preserve source cue order or may reorder independent mid-line cues when grammar flips (SVO ↔ SOV).
3. **Audio-synced reveal & player speed settings:** How player `textRevealSpeed` (including `instant`), click-to-reveal-rest, `[pause]`/`[wait]` tags, and Voice seeking/pausing interact when a Reveal Timing Track is driving reveal from Voice playback.
4. **Reveal timing storage & waveform lane UX:** Confirm canonical sidecar/embedded storage format (shared convention with **3B**'s viseme sidecar), how Dialogue lines reference localized timing tracks, and how the Dialogue/Audio waveform lane lets authors snap timing markers and `speaker-expression` cues to vocal peaks.
5. **Weighted expression cues (`weight: 0..1`):** Confirm how weighted `speaker-expression` cues interact with `isBinary` VRM expressions, 2D layered Characters (ignore vs. threshold/diagnostic), and multi-expression layering vs. single active expression.

---

### 3B. Stylized 3D/VRM Speech, 15-Viseme Lip-Sync & Expressive Avatar Polish

**Primary Goals:**
1. Unlock real VRoid/VRM 1.0 avatars shipping with extra morphs (ARKit/VRChat blendshapes) without shader-variant overhead, keeping geometry/shape-key creation in external 3D tools (Blender/VRoid) while NovelTea handles expression composition, dialogue track baking/tweaking, and live Character + Audio preview.
2. Deliver stylized **15-viseme / VRM-5 lip-sync** across Romance languages, Japanese, Chinese, and other major languages with **zero mandatory AI dependencies**—using a clean, decoupled host generator seam so the built-in zero-AI MFCC estimator can be swapped or supplemented later with zero runtime or Editor UI churn.
3. Guarantee that bold, exaggerated anime expressions never fight 15-viseme lip-sync via **unified mouth-channel arbitration and resting-mouth ducking**.
4. Smooth VRM expression/gaze transitions with **Twink** and expose fine-grained gaze bone weights, eye-only angle offsets, and blink presets/triggers for natural character acting.

**Planned Scope:**
- **Morph Target Capacity Bump (`64 → 256`):**
  - Raise `model_limits::morph_targets` from `64` to `256` (zero shader-variant overhead under NovelTea's dirty-checked sparse CPU morph blending) so off-the-shelf VRoid/VRM 1.0 avatars shipping with extra morphs import cleanly and can be combined into authored Character Expressions—without introducing photorealistic 52-channel audio-to-face baking.
- **Canonical 15-Viseme Mouth Track & Decoupled Zero-AI Host Generator:**
  - Engine-owned prepared **15-Viseme Mouth Track** attached to physical Audio Assets (strictly `Disposable`, recording/locale-specific; Oculus/VRChat viseme set covering `PP`/`FF`/`CH`/`SS`/`nn`/`RR` + vowels), keeping player runtimes 100% ML-free.
  - Runtime projection in `CharacterModelSpeaking` (sampled from `RuntimeAudioAdapter`'s live Voice playhead): direct 15-viseme morph/expression bindings → automatic 5-vowel VRM 1.0 fallback with `PP` forced mouth closure → existing RMS / text-activity fallback when no track is present.
  - **Decoupled host generator boundary (`PCM → VisemeTrack`):** The canonical prepared track format is the sole contract between tooling, the Editor, and the player runtime. Ship a swappable host-only **zero-AI C++ MFCC estimator** in `tools/` as the default *"Auto-Generate Visemes"* backend, paired with a manual waveform keyframe editor (with a **Character preview picker** in the Audio Asset Editor to audition any Character speaking any Audio Asset live) and a canonical *"Import Track"* path for external tools (Rhubarb, local ONNX aligners, or optional ComfyUI workflows). Swapping the default estimator later touches only that isolated host generator.
- **Expression ↔ 15-Viseme Mouth-Channel Arbitration:**
  - Treat all configured speaking viseme bindings (VRM 5 presets, custom 15-viseme expressions, or raw morph targets) as one unified `Mouth` channel honoring VRM `overrideMouth`.
  - Support **resting-mouth ducking while speaking**: keep an Expression's upper face (eyes, brows, cheeks, blush/gloom `materialColorBinds`, UV swaps) at 100% while smoothly attenuating its conflicting mouth morphs via a Twink-smoothed speaking presence signal during active speech—and honor explicit `overrideMouth: block` expressions for intentionally locked mouths (e.g., gritted teeth or a silent gasp).
- **Twink-Backed Expression Smoothing, Gaze Customization & Blink Polish:**
  - Replace raw linear expression fade timers and hand-rolled `-expm1` gaze damping with strictly `Disposable` **Twink** primitives (`twink::Easing`, `twink::DampedValue`, optional `twink::Spring`) for smooth, velocity-preserving, interrupt-safe facial transitions (honoring continuous `[0, 1]` expression weights from **3A**).
  - Expose configurable `headWeight`, `neckWeight`, `chestWeight`, and optional eye-only `eyeOffsetDeg` / angle gaze controls on `ModelGazeIntent` and `Stage Controller` so Lua can script natural eye darts, saccades, and side-glances without dragging the head/torso.
  - Expand `CharacterModelBlink` built-in modes (e.g., **blink-on-large-gaze-shift** and natural distribution presets) plus a disposable `node:trigger_blink()` method on `Stage Controller`.

**Existing Code Seams to Read Before Grilling:**
- `docs/rendering/MODELS.md`, `docs/runtime/AUDIO_PLAYBACK.md`, `docs/engine/CHARACTER.md`
- `engine/include/noveltea/core/prepared_model.hpp` (`model_limits::morph_targets`), `engine/include/noveltea/core/model_humanoid_intent.hpp`, `engine/include/noveltea/core/character_automatic_motion.hpp`, `engine/src/core/character_automatic_motion.cpp`
- `engine/src/vrm/humanoid.cpp`, `engine/src/stage_presentation.cpp`, `engine/src/runtime_audio_adapter.cpp`, `tools/project_authoring/model_preparation.cpp`
- `engine/src/script/lua/bind_stage_controller.cpp` (for `node:trigger_blink()` and gaze overrides)

**Pre-Grilling Decision Frontier:**
1. **Prepared viseme track storage & sidecar format:** Lock the binary/metadata sidecar convention on physical Audio Assets (shared with **3A**'s reveal timing track), keyframe quantization/interpolation, and whether the track container should stay general enough (named sparse channel curves) to optionally accept future curve sets without a format rewrite.
2. **Decoupled MFCC estimator & manual waveform editor scope:** Confirm the `PCM → VisemeTrack` host interface, MFCC calibration/defaults (how 5-vowel acoustic formants + energy/silence/sibilance heuristics map onto the 15-viseme schema), manual keyframe editing affordances in the Audio Asset Editor, and live Character + Expression + Audio audition preview.
3. **Expression ↔ 15-viseme mouth arbitration:** Define how an Expression identifies mouth-conflicting morphs vs. upper-face morphs (explicit mouth-morph tags/groups vs. automatic overlap detection against bound viseme morphs, plus per-Expression mouth policy: `duck` | `blend` | `block`), and lock default 15-viseme → VRM-5 projection rules (including `PP` closure) and per-Character binding overrides.
4. **Optional loudness-driven mouth emphasis:** Confirm whether live Voice RMS (already computed by `RuntimeAudioAdapter`) should optionally modulate viseme opening amplitude slightly so yelling opens wider than whispering.
5. **Twink smoothing, gaze weights & blink triggers:** Confirm which Twink smoothing/spring knobs live on Character Profiles vs. per-cue overrides, exact clamping/composition rules for `eyeOffsetDeg` + `headWeight`/`neckWeight`/`chestWeight`, and thresholds for `blink-on-large-gaze-shift`.

---

### 4. 3D / Point-and-Click Ergonomics & UI/World Bridge

**Primary Goals:**
1. Close the remaining UI ↔ 3D World and point-and-click ergonomics gaps carried over from earlier phases—especially embedding live 3D views inside RmlUi modals (e.g., *Phoenix Wright* 3D Court Record preview), interactive in-world screens (*Myst* terminals/keypads), character-held props, and inventory drag-and-drop.
2. Keep these items modular so they can be grilled as one cohesive polish spec or pulled forward individually as needed by a game.

**Planned Scope:**
- **Live `SurfaceOutput` Embeds in RmlUi & Diegetic Surface Input Forwarding:**
  - Allow RmlUi elements (`<img>` / custom element) to bind a named Stage `SurfaceOutput` (displaying live 3D/2D camera feeds inside `GameUi`/`Modal` chrome without alpha-hole hacks).
  - Forward pointer UV input from a display surface (either an RmlUi embedded feed or a 3D mesh consuming a `SurfaceOutput`) into the producing Stage's camera/controller (resolving the deferred Phase 4 diegetic `Render Surface` interactive `Stage Activity` item).
- **`Model Node` Bone Sockets (General `Stage Node` Parenting to Model Bones):**
  - Allow any `Stage Node` (props, evidence items, `Particle Emitter`, `Light`, `AudioSource`, `Input Region`) to parent cleanly to a named `Model Node` bone binding on an ancestor `Model` attachment.
- **Authored Logical Pixel Dimensions for `LayoutSurface`:**
  - Replace the current `full_viewport` framebuffer allocation on diegetic 3D `LayoutSurface`s with authored logical `{ width, height }` dimensions so multiple compact in-world screens/keypads stay cheap in GPU memory.
- **Inventory Drag-and-Drop onto Room-Claimed `Drop Surface`s:**
  - RmlUi/Host drag gesture, hover-valid preview, and drop dispatch over the existing explicit UV/slot `move_interactable` Drop contract.

**Existing Code Seams to Read Before Grilling:**
- `docs/architecture/SPATIAL_STAGE_CONTRACTS.md` (Camera feeds, `LayoutSurface`, `Drop Surface`)
- `docs/rendering/MODELS.md` (Authoritative vs. disposable pose layers & picking)
- `docs/ui/RMLUI_RUNTIME_UI.md`, `engine/src/ui/rmlui/rmlui_host.cpp`, `engine/src/ui/rmlui/runtime_ui.cpp`
- `engine/src/core/spatial_stage.cpp`, `engine/src/stage_presentation.cpp`

**Pre-Grilling Decision Frontier:**
1. **Bone-socket pose tier & picking:** Confirm whether bone-socketed child `Stage Node`s follow the authoritative pose (for gameplay-pickable children) vs. disposable/spring pose (for visual-only props/emitters), matching `MODELS.md`'s picking invariant.
2. **RmlUi `SurfaceOutput` ownership & DAG ordering:** Lock how an RmlUi Layout declares its dependency on a Stage `SurfaceOutput` (preserving acyclic Stage-before-RmlUi render order and `FeatureContractGraph` validation) and what happens when the producing Stage is unmounted or paused.
3. **Diegetic input forwarding capture & focus:** Define pointer capture, hover exit, and keyboard focus handoff when interacting with a forwarded `SurfaceOutput` or `LayoutSurface`.
4. **Inventory drag-and-drop UX & fallback:** Confirm touch/gamepad accessibility parity alongside pointer drag-and-drop (preserving existing click-based Command Builder workflows).

---

## Backlog & Separately Scheduled Specs

Carried over from `docs/rendering/plans/PRESENTATION_ROADMAP.md` (retiring already-closed `#817` and promoting walkable collision, diegetic surface input, `LayoutSurface` dimensions, bone sockets, and Inventory drag-and-drop into Specs 2 and 4 above) plus newly deferred major systems:

### Speech & Authoring Systems Backlog
- **TTS & Voice Asset Management (ComfyUI-Backed):** A dedicated voice-generation and management system analogous to NovelTea's Localization workspace—supporting a **script-first → ComfyUI TTS → forced-alignment sync** workflow. Consumes Spec 3A's `[say=...]` phonetic tag, `extract_spoken_text()` projection, and authored `speaker-expression` cues as TTS conditioning to generate, audition, version, track stale edits, and bind localized Voice Assets per Character and locale, then runs forced alignment + 15-viseme baking so ActiveText reveal, mid-line cues, and lip-sync lock automatically to the generated audio's real delivery timing.
- **Optional Host-Side SER-to-Expression Translation & TTS Delivery QA:** Keep the player runtime strictly **expression-first** (never adding a parallel runtime "emotion" taxonomy). If real TTS testing warrants it, add an optional host-side Speech Emotion Recognition pass (using commercial-safe standalone models such as `emotion2vec+` or `SenseVoiceSmall`—never NVIDIA `Audio2Emotion` outside Audio2Face) that caches raw `0.0–1.0` probability matrices strictly on the author's machine and translates them into Character Expressions via configurable thresholds, top-K caps, ducking, and intensity tiers for: (1) drafting editable `speaker-expression` cues, (2) pruning and baking sparse `[0, 1]` expression-weight curves, (3) intensity-shaping authored expressions to match TTS vocal peaks, and (4) flagging batch TTS delivery mismatches (e.g., scripted `furious` line generated as `neutral`).
- **Optional Local ONNX Forced-Alignment / Viseme Generator Backend:** Plug an opt-in downloadable Apache-2.0 local ONNX backend (such as `Cis-Labs/omniasr-ctc-300m-forced-aligner` or `Qwen/Qwen3-ForcedAligner-0.6B`) behind Spec 3A/3B's decoupled host generator interface for authors who want neural alignment without running a ComfyUI server.

### Rendering, Backend & Rich-Media Backlog
- **WebGPU Backend (`bgfx` `renderer_webgpu.cpp` / `emdawnwebgpu`) & Optional Compute Upgrade:** Track as a standalone platform/backend ticket once `bgfx`'s Emscripten WebGPU path (`emdawnwebgpu` swapchain resize, `bgfx::readTexture`, `rmlui-bgfx` validation) and browser coverage mature. Once `BGFX_CAPS_COMPUTE` is available across target platforms, the 3-`vec4` `NtParticle` contract allows adding an opt-in compute particle backend without rewriting existing ping-pong shaders.
- **Host-Side `.exr` / `.hdr` Asset Import:** Optional build-time conversion of linear OpenEXR / Radiance HDR assets (e.g., Blender-rendered HDR backgrounds, skyboxes, or IBL probes) to `RGBA16F` / KTX2 if 3D authoring demand emerges (keeping consumer HDR gain-map formats out of the runtime).
- **Shared Texture Compression:** Per-image `lossless` vs. compressed policy, `texturec` preview caching, and direct KTX upload shared across 2D artwork and prepared 3D Model textures.
- **Spine & Live2D Character Presentation Backends:** Optional compile-time engine-layer Feature Modules underneath the existing polymorphic `Character Presentation Profile` (`compiledFeatures`-gated).
- **Offline Single-Image → 2.5D Stage Prep Tooling:** Out-of-runtime CLI / `noveltea-gen` helper for monocular depth slicing, edge-bleed cutout extraction, background disocclusion inpainting, linear RGB mask packing, and emitting perspective-locked `(d - z) / d` 3D World Stage YAML (never linked into the C++ runtime).
- **`ShaderRole::RmlUiFilter`:** Already reserved in `MaterialRole`; implement bounded RmlUi layer filter effects when needed.
- **Optional `3D World` group `flatten`:** Deferred from the 3D polish backlog until concrete demand emerges.

### Gameplay, Accessibility, UI & Engineering Debt Backlog
- **Screen-reader integration & image alt text:** Backend-neutral announcement stream, image alt text metadata, Web ARIA live region, and native OS accessibility bridges (AT-SPI, UIA, NSAccessibility, Android TalkBack).
- **Bare `Composition` activity launches:** Deferred from Phase 4 (currently thin wrapper `Stage`s host reusable `Composition` activities).
- **Built-in system Layout visual shell redesign:** Tracked in `docs/archive/reports/BUILT_IN_LAYOUT_AUDIT.md`.
- **Tracked engineering follow-ups:** `#839` (procedural 3D model test consolidation), `#840` (60 FPS aggregate VRM spring headroom).

<!-- not-in-repo: renderer_webgpu.cpp -->
