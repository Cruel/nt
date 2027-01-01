# Interactive Gameplay, Camera, Speech & 3D Exploration Roadmap

**Status:** Active (Planned — next wave after the [Presentation Roadmap](../../rendering/plans/PRESENTATION_ROADMAP.md), which stays active until its remaining review passes finish and it is archived into `docs/archive/plans/`).
**Last updated:** 2026-12-31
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
    classDef implemented fill:#1b4332,stroke:#74c69d,color:#edf2f4

    CAM["<b>1. Same-Stage Cameras &amp;<br/>Direct Transform/FOV Easing</b><br/>set-stage-camera · Eased Transform/LookAt"]:::implemented
    SPATIAL["<b>2. Spatial Controller, Kinematic<br/>Collider, 3D Input &amp; HUD Channel</b><br/>World Queries · move_and_slide · Two-Way RmlUi"]:::queued
    DLG["<b>3A. Interactive Dialogue &amp;<br/>Audio-Synced ActiveText</b><br/>Interrupts · Anchors · [say] · Blips · Timing"]:::implemented
    AVATAR["<b>3B. Stylized 15-Viseme Lip-Sync<br/>&amp; Expressive Avatar Polish</b><br/>256 Morphs · 15-Viseme · Mouth Ducking · Twink"]:::implemented
    BRIDGE["<b>4. 3D &amp; Point-and-Click<br/>UI/World Bridge</b><br/>RmlUi Surface Feeds · Bone Sockets · Layout Size · D&amp;D"]:::queued

    SPATIAL -.-> BRIDGE
    DLG -. "shared Voice playhead<br/>&amp; sidecar seam" .- AVATAR
```

| Spec | Dependencies | Readiness | Core Focus |
|---|---|---|---|
| **1. Same-Stage Camera Choreography & Direct Stage Transform/FOV Easing** | None | Implemented (`#1077`–`#1088`, certification evidence in `#1089`; spec [#1076](https://github.com/Cruel/nt/issues/1076), [ADR 0030](../../adr/0030-stage-camera-selection-and-direct-transform-easing.md)) | Per-output Camera Selection, synchronized Stage Node transform and lens easing, captured `lookAt`, continuous Camera inheritance and pure resolve hooks. |
| **2. Spatial Controller Primitives, Kinematic `Collider`, 3D Input & Two-Way Controller ↔ RmlUi Channel** | Shared aim solver and selectors with **1**, which are delivered | Implemented (`#1091`–`#1104`, certification evidence in `#1105`; spec [#1090](https://github.com/Cruel/nt/issues/1090), [ADR 0031](../../adr/0031-stage-controller-spatial-queries-and-hud-channels.md)) | World-space queries and projection, planar movement and 3D Collider queries, pointer lock, analog gamepad axes and disposable HUD Channels. |
| **3A. Interactive Dialogue & Audio-Synced ActiveText** | None *(shares Voice playhead & prepared sidecar seam with **3B**)* | Implemented & certified (`#1050`–`#1062`, `#1107`, certified in `#1063`; spec [#1049](https://github.com/Cruel/nt/issues/1049), [ADR 0028](../../adr/0028-voice-playback-prepared-speech-tracks-and-dialogue-reveal-authority.md)) | Mid-line Dialogue interrupts, payloads, branching continuations & testimony navigation; out-of-band displayed-grapheme point & span cues + `[say=...]` phonetic tag; optional `[0, 1]` expression weight; ActiveText reveal audio blips; prepared audio-to-text reveal timing track playback + waveform adjustment & canonical track import. |
| **3B. Stylized 15-Viseme Lip-Sync & Expressive Avatar Polish** | Delivered on `#1049` (`#1052`, `#1053`, `#1057`–`#1061`, `#1107`) | Implemented & certified (`#1065`–`#1074`, certified in `#1075`; spec [#1064](https://github.com/Cruel/nt/issues/1064), [ADR 0029](../../adr/0029-stylized-viseme-lip-sync-mouth-arbitration-and-expressive-avatar-control.md)) | `model_limits::morph_targets` `64 → 256` per mesh (`4M` sparse deltas/model) + host-prepared blink-safe per-vertex `mouth_mask`; canonical 15-viseme / VRM-5 prepared lip-sync with decoupled zero-AI MFCC generator, waveform Viseme lane & Audio Asset Character audition; categorical Expression ↔ 15-viseme smooth mouth override, post-smoothing `PP` closure & `[0, 1]` VRM clamping; Twink-backed `Disposable` expression/gaze smoothing; customizable gaze weights, eye-only offsets & blink presets/triggers. |
| **4. 3D / Point-and-Click Ergonomics & UI/World Bridge** | Soft dependency on **Spec 2** (shared pointer/input conventions) | Pre-grilling *(modular — may grill as one spec or split per slice)* | Live `SurfaceOutput` embeds inside RmlUi + diegetic `Render Surface` pointer UV input forwarding; `Model Node` bone sockets; authored logical pixel dimensions for `LayoutSurface`; Inventory drag-and-drop onto Room-claimed `Drop Surface`s. |

> **Schema cutover coordination:** Serialize atomic cutovers touching `engine/contracts/stage-node-attachments.json`, `contracts.tsv`, compiled-project wire, Save File V1, or `feature-lab` under `SCHEMA_VERSION_POLICY.md`. Specs 1 and 2 share one domain aim solver and the ADR 0030 selector conventions. Coordinate those changes regardless of implementation order. When grilling **3A** and **3B** back-to-back, pass the first spec's proposed ADR into the second session so the shared Voice playhead timestamp (`RuntimeAudioAdapter`) and prepared Audio Asset sidecar convention align cleanly.

---

## Pre-Grilling Design Handoffs & Decision Frontiers

### 1. Same-Stage Camera Choreography & Direct Stage Transform/FOV Easing

**Primary Goals:**
1. Switch and smoothly blend between multiple authored Cameras on the **same mounted Stage** without faking Room transitions or authoring $N^2$ pairwise `MotionTrack`s (supporting *Phoenix Wright* multi-camera courtrooms, *Danganronpa* circular trials, and *The Room* / *Myst* viewpoint shifts inside a single Room).
2. Let Scenes, Dialogue cues, and gameplay Lua move, rotate, zoom, change FOV, or aim (`lookAt`) public Stage Nodes and Cameras at any depth directly—instantly or eased from the currently displayed pose—with full Save, Rollback, and Semantic Skip fidelity.
3. Close the parity gap in pure `stage_presentation` resolve hooks (which currently expose `set_node_position` but not rotation, scale, zoom, or FOV).

**Planned Scope:**
- **Durable Same-Stage Camera Selection (`set-stage-camera`):**
  - Address a mounted output by mount owner, slot and output selector. Choose the Camera Selection owner separately and switch via `cut` or finite `blend` (duration, easing, clock, skippable, await).
  - Persist Camera Selection layers and the underlying inherited Camera and position compensation sparsely in Save File V1. Preserve `sc2:` hashes for unaffected Projects.
  - Reuse ADR `0027`'s commit-on-start pattern: desired state commits the target Camera immediately while `StageTransitionBackend` / `PresentationCoordinator` interpolates pose and lens visually from the currently displayed camera; passive Save leaves the blend running, while Load, Rollback, and Semantic Skip settle cleanly on the target Camera.
- **Direct Stage Node Transform, Lens & `lookAt` Control:**
  - Add Scene step + Dialogue cue + `noveltea.stages.*` Lua APIs (`set_transform`, `set_camera_lens`, and waiting variants where yielding is allowed) for durable instant or eased updates to position, rotation (or `lookAt` target node/world point), scale, Canvas zoom, orthographic vertical size and perspective vertical FOV.
  - Extend pure `noveltea.stage_presentation` resolve hooks with rotation, scale, projection-specific lens values and Camera Selection.
  - Allow one transform patch to move a Camera and change its lens in sync. Gameplay Lua can query committed selection, transform and lens values.
- **Authoring and acceptance**
  - Share target, aim, lens and timing controls across Scene Events and Dialogue point cues. Support deterministic Scene preview where the source context is available. Keep integrated Dialogue playback in the separate Dialogue Editor revamp.
  - Use a Camera Choreography Feature Lab station for live switching, moving rigs, independent feeds, Dialogue, picking, spatial sound, ambient motion and continuous Room handoff. Cover replacement, barriers and saved state in automation.

**Existing Code Seams to Read Before Grilling:**
- `docs/adr/0027-animated-composition-inputs-and-ambient-motion-entries.md` (commit-on-start easing & per-channel replacement precedent)
- `docs/architecture/SPATIAL_STAGE_CONTRACTS.md`, `docs/rendering/PRESENTATION_STATE_AND_TRANSITION_SPEC.md`
- `engine/include/noveltea/core/spatial_stage.hpp` (`StageOutput`, `StageDesiredState`, `MountedStage`), `engine/include/noveltea/core/feature_state.hpp`, `engine/include/noveltea/core/presentation_operation_contracts.hpp`
- `engine/src/stage_transition.cpp`, `engine/src/stage_presentation.cpp`, `engine/src/runtime/runtime_executor.cpp`, `engine/src/script/lua/bind_runtime_capabilities.cpp`

**Design decisions:** Settled in [#1076](https://github.com/Cruel/nt/issues/1076) and [ADR 0030](../../adr/0030-stage-camera-selection-and-direct-transform-easing.md). The specification covers Camera Selection ownership, inherited position continuity, neutral blending and picking, one-time aim, synchronized transform and lens changes, Lua reads and writes, and Motion Track replacement.

---

### 2. Spatial Controller Primitives, Kinematic `Collider`, 3D Input & Two-Way Controller ↔ RmlUi Channel

**Specification:** [#1090](https://github.com/Cruel/nt/issues/1090). [ADR 0031](../../adr/0031-stage-controller-spatial-queries-and-hud-channels.md) records the accepted design. Use the parent issue for implementation ticketing and integrated certification. Coordinate the shared domain aim solver, Camera Selection and mount selectors with [ADR 0030](../../adr/0030-stage-camera-selection-and-direct-transform-easing.md).

**Primary Goals:**
1. Give `Stage Controller` Lua the missing spatial math, projection, and picking primitives needed to script 3D evidence examination, 3D levers/dials, crosshair inspection, and floating 3D prompts without engine hardcoding.
2. Replace dedicated "walkable regions" with a general, lightweight, deterministic **kinematic `Collider` attachment + spatial queries** (`move_and_slide`, `overlap`, `raycast`) that covers *Danganronpa* / *Hotel Dusk* corridor exploration and *Myst* ray interactions without introducing a rigid-body physics engine.
3. Add 3D-ready host inputs (relative mouse / pointer lock and analog gamepad axes).
4. Add a **two-way strictly `Disposable` data & event channel** between `Stage Controller`s (both Ambient and modal `Stage Activity`) and RmlUi Layouts—unlocking live minimaps, 3D evidence inspection HUDs, floating interaction prompts, and stylized RmlUi overlays over 3D Stages without polluting `SessionState` or breaking modal Activity read-only authority.

**Planned Scope:**
- **World-Space & Projection Primitives in `Stage Controller`:**
  - `ControllerNode`: `world_position()`, `world_rotation()`, `world_matrix()`, `local_to_world(point)`, `world_to_local(point)` and `look_at(target, up?)`. Aim from the pivot. Advise authors aiming a Camera with a nonzero pivot to use a zero-pivot Camera under a parent rig for exact framing.
  - `ControllerContext`: `viewport`, `world_to_screen` (unclamped pixels and viewport-relative coordinates, omitted behind the Camera), World `screen_to_ray`, Canvas `screen_to_world` and reticle `pick_at`. Follow ADR 0030 output selectors. Use current logical Camera and lens writes even under pointer lock.
- **Generalized Kinematic `Collider` Attachment & Stateless Queries:**
  - Register `collider` in `engine/contracts/stage-node-attachments.json` (valid on 2D Canvas and 3D World Stage Nodes) with multiple named Colliders per Node. Support solids, triggers, polygonal containment unions and disposable enabled-state and layer overrides. Include transient Colliders and spawned Compositions.
  - Pure, stateless, deterministic C++ query functions in `noveltea_domain` exposed to `Stage Controller`:
    - `ctx:move_and_slide(origin, delta, radius, options?)` (continuous swept circle on Canvas XY or World XZ, optional mover vertical extent, default four slides and full contact identities). Invalid starts stay put. `ctx:nearest_valid_position(...)` requires finite positive `max_distance` up to 1,000 m or 65,536 Canvas reference pixels. Exhausting the deterministic work budget returns `spatial.query_budget_exceeded`.
    - `ctx:overlap_point / overlap_sphere / overlap_box(...)` (trigger volumes, proximity prompts, floor-material zones)
    - `ctx:raycast(...)` (first-person inspection, line-of-sight, 3D drag planes)
  - Evaluate only enabled, selected geometry. Tilted World solids and triggers support inspection. Planar movement requires upright obstacles where orientation matters. Use `node:collider_identity(collider_id)` to exclude a shape before the first query. Provide edit-only `ViewportEditOverlay` wireframes.
- **3D Host Input (Pointer Lock & Analog Gamepad Axes):**
  - Route locked mouse motion, buttons and wheel exclusively to the owner. Follow [ADR 0031's locked event contract](../../adr/0031-stage-controller-spatial-queries-and-hud-channels.md#unlocking-the-mouse-is-separate-from-cancelling-an-activity). Clear hover, return `nil` from `ctx.input:pointer()` and suspend cursor arbitration until immediate resumption on release. The first physical Escape only unlocks. Cover desktop and Web acquisition, denial and release.
  - Expose `ctx.input:analog_axis(...)` and `ctx.input:stick(...)` with scalar and radial deadzones while preserving existing digital actions.
- **Two-Way Disposable `Stage Controller` ↔ RmlUi Channel:**
  - **Controller → RmlUi:** A Layout declares `contract.hud`. Controllers publish disposable structured values through `ctx:set_hud_value(key, value)` and `ctx:patch_hud(table)` to the mount-local `hud` root of the `noveltea` model. Flush mount writes before an Activity overlay first appears.
  - **Activity overlays:** Inherit the primary Controller's `hudLayout` unless `showHud: false`. Expose the inherited Layout in the Scene Editor. Default to hiding ambient gameplay Layouts and allow an explicit display-only `duringModalActivity: visible` override. Neither policy lets a background Layout influence input, pause, dismissal or the cursor.
  - **Inset placement:** Keep the overlay full-viewport. Expose mount-local `activity_bounds` beside `hud` in `noveltea`. Non-Activity Mounts report `available = false` with a full-viewport rectangle and `nil` from `Game.mount_context():activity_bounds()`. Unhandled clicks outside the Activity stay inside the modal boundary.
  - **Ambient connections:** Persist the declarative mount selector, public Controller path and visibility policy. Restore against fresh occurrences. Expose `hud_connected` beside `hud` and through `Game.mount_context():hud_connected()`.
  - **RmlUi → Controller:** Mounted gameplay Layouts and optional Activity-owned overlays send typed disposable UI events to a connected Controller (`Game.ui.send_stage_event(...)`), handled by an optional `on_ui_event(ctx, name, payload)` controller export. Only the primary Activity Controller may settle through `ctx:finish` or `ctx:cancel`. Ambient gameplay commands and signals use the existing atomic batches under ADR `0010`.

**Reference docs and code seams for the specification:**
- `docs/adr/0010-stage-controllers-and-activities.md`, `docs/ui/RMLUI_RUNTIME_UI.md`, `docs/ui/LAYOUT_MOUNTS.md`
- `engine/contracts/stage-controller-api.json`, `engine/contracts/stage-node-attachments.json`, `engine/contracts/rmlui-data-model.json`, `engine/contracts/lua-api.json`
- `engine/src/script/lua/bind_stage_controller.cpp`, `engine/src/host/stage_controller_host.cpp`, `engine/src/host/host_input_router.cpp`
- `engine/include/noveltea/core/spatial_stage.hpp`, `engine/include/noveltea/core/spatial_math.hpp`, `engine/src/core/spatial_math.cpp`, `engine/src/stage_presentation.cpp`
- `engine/include/noveltea/core/layout_contracts.hpp`, `editor/src/shared/project-schema/authoring-layouts.ts`, `engine/src/core/feature_contract_graph.cpp`
- `engine/src/presentation/runtime_layout_manager.cpp`, `engine/src/host/cursor_presentation.cpp`
- `engine/src/ui/rmlui/runtime_ui.cpp`, `engine/src/ui/rmlui/runtime_ui_data_model.cpp`, `engine/src/ui/rmlui/rmlui_host.cpp`

**Verification handoff for implementation tickets:**
- **V1:** Change each public contract atomically with its producers, consumers, generated references, fixtures and parity checks. Exercise geometry in `tests/core/spatial_stage_tests.cpp`, Lua and input in `tests/host/stage_controller_runtime_tests.cpp`, `tests/host/stage_controller_contract_tests.cpp` and `tests/host/host_input_router_tests.cpp`. Verify locked event field presence, stale pointer suppression and immediate cursor recovery without a click.
- **V1:** Exercise per-Mount model isolation, bounds defaults, first-frame values and suppression in `tests/ui/runtime_ui_data_model_tests.cpp` and `tests/ui/runtime_layout_manager_tests.cpp`. Cover Activity authority and restoration in `tests/script/typed_runtime_session_stage_controller_tests.cpp` and headless outcomes in `tests/native_cli/stage_activity.py`.
- **V2:** Assign integrated acceptance below to one certification owner blocked by all implementation slices. Set the deterministic geometry work limit from benchmarks before certification. Include Web pointer-lock gestures and denial, cross-feature regression and Agent Kit drift review. Leave packaged release and physical-device qualification to V3.

**Integrated acceptance:**
- Build a connected Feature Lab exploration and inspection station. Cross adjoining rooms around a courtyard, open a door with a separate proximity trigger, carry a continuous Stage between Rooms and explicitly commit exploration position at a meaningful checkpoint.
- Use mouse look, gamepad movement, a minimap, floating prompts and reticle picking. Open an inset 3D evidence Activity with drag rotation, rotate/reset/examine/cancel controls and a display-only ambient overlay.
- Add a Canvas companion for polygon movement, mirrored geometry and transient triggers. Automate numeric boundaries, failed admission, stale identities, budget exhaustion, Save reconstruction, Replay at different frame rates and input arbitration. Check HUD budgets and seam tolerances on native and Web. Require ordinary 2D VN parity with zero unused allocations or per-frame work for these features.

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
- **Out-of-Band Displayed-Grapheme Cue Spans, `[say=...]` Phonetic Tag & Weighted Expression Cues:**
  - Retire editor-only `[nt-cue ...]` tokens and code-point offsets atomically in favor of out-of-band displayed-grapheme point and span placements (`position: { start, end?, order }`) keeping Dialogue prose clean while preserving single-source cue payloads and static `FeatureContractGraph` validation (settled in `#1049` / ADR `0028`).
  - Add an ActiveText phonetic override tag (e.g., `[say=...]...[/say]`) that renders inner display text normally, strips cleanly in `TextLog`/display, and exposes a canonical `extract_spoken_text()` projection for future ComfyUI TTS workflows and transcript-assisted forced alignment.
  - Add an optional `weight` (`0.0–1.0`, default `1.0`) field on `speaker-expression` cues (and expression overrides) so VRM/3D expression intensities can be authored directly and targeted by future host-side SER-to-Expression tools without adding a second emotion taxonomy to the engine.
- **ActiveText Speech Blips & Prepared Audio-Synced Text Reveal:**
  - Lightweight reveal audio blip profile (Character / Text Style: audio asset, grapheme cadence, pitch jitter, skip whitespace/punctuation, auto-mute during pauses, Skip, or active Voice audio).
  - Optional host-prepared **Reveal Timing Track** (sparse `(graphemeIndex, timeMs)` checkpoints per localized Voice clip + line) so `ActiveTextPlayback` tracks the live Voice playhead (`RuntimeAudioAdapter`) when paired audio exists—landing text reveals, `[fx=...]` glyph shaders, and mid-line cues on the voice actor's delivery, while falling back cleanly to markup pacing when unvoiced or instant-revealed.
  - Zero-AI baseline + optional external alignment boundary: manual timing-marker placement/adjustment on the waveform lane in the Editor + a canonical CLI/Editor import path for externally produced timing tracks (e.g., optional ComfyUI workflows or Apache-2.0 local ONNX aligners such as `Cis-Labs/omniasr-ctc-300m-forced-aligner` or `Qwen/Qwen3-ForcedAligner-0.6B`—never non-commercial `CC-BY-NC` MMS-FA checkpoints).

**Existing Code Seams to Read Before Grilling:**
- `docs/engine/DIALOGUE.md`, `docs/rendering/ACTIVE_TEXT.md`, `docs/runtime/AUDIO_PLAYBACK.md`, `docs/editor/LOCALIZATION.md`
- `editor/src/shared/project-schema/authoring-dialogues.ts`, `editor/src/shared/project-schema/displayed-text.ts`
- `engine/src/runtime/runtime_executor_dialogue.cpp`, `engine/src/runtime/flow_executor_dialogue.cpp`
- `engine/include/noveltea/active_text_playback.hpp`, `engine/src/active_text_playback.cpp`, `engine/src/core/rich_text.cpp`, `engine/src/ui/rmlui/active_text_presenter.cpp`
- `engine/src/runtime_audio_adapter.cpp`

**Decision Frontier Status:** Settled in `#1049` and [ADR 0028](../../adr/0028-voice-playback-prepared-speech-tracks-and-dialogue-reveal-authority.md) (implemented in `#1050`–`#1062` and `#1107`; V2 certified in `#1063`).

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
- **Expression ↔ 15-Viseme Categorical Mouth Arbitration & `[0, 1]` VRM Clamping:**
  - Treat the 15-viseme Speech Layer as categorically distinct from Character Expressions (never allowing a Character Expression to lock or freeze speech, even when a raw VRM export sets `overrideMouth: block`; raw non-Character `Model` occurrences retain strict VRM 1.0 `overrideMouth` semantics per ADR `0017`).
  - Support **smooth mouth override while speaking** (`mouthPolicy: override` default, or `blend` for subtle mouth tints with `PP` closure precedence): keep an Expression's upper face (eyes, brows, cheeks, blush/gloom `materialColorBinds`, UV swaps) at 100%—even on mixed whole-face morphs such as `Fcl_ALL_Joy` / `face_happy` via host-prepared per-vertex `mouth_mask` attenuation—while clamping accumulated VRM expression, viseme, and blink morph outputs to `[0.0, 1.0]` and supporting optional per-Expression `blinkPolicy` (`inherit` | `block` | `allow`).
- **Twink-Backed Expression Smoothing, Gaze Customization & Blink Polish:**
  - Replace raw linear expression fade timers and hand-rolled `-expm1` gaze damping with strictly `Disposable` **Twink** primitives (`twink::Easing`, `twink::DampedValue`, optional `twink::Spring`) for smooth, velocity-preserving, interrupt-safe facial transitions (honoring continuous `[0, 1]` expression weights from **3A**).
  - Expose configurable `headWeight`, `neckWeight`, `chestWeight`, and optional eye-only `eyeOffsetDeg` / angle gaze controls on `ModelGazeIntent` and `Stage Controller` so Lua can script natural eye darts, saccades, and side-glances without dragging the head/torso.
  - Expand `CharacterModelBlink` built-in modes (e.g., **blink-on-large-gaze-shift** and natural distribution presets) plus a disposable `node:trigger_blink()` method on `Stage Controller`.

**Existing Code Seams to Read Before Grilling:**
- `docs/rendering/MODELS.md`, `docs/runtime/AUDIO_PLAYBACK.md`, `docs/engine/CHARACTER.md`
- `engine/include/noveltea/core/prepared_model.hpp` (`model_limits::morph_targets`), `engine/include/noveltea/core/model_humanoid_intent.hpp`, `engine/include/noveltea/core/character_automatic_motion.hpp`, `engine/src/core/character_automatic_motion.cpp`
- `engine/src/vrm/humanoid.cpp`, `engine/src/stage_presentation.cpp`, `engine/src/runtime_audio_adapter.cpp`, `tools/project_authoring/model_preparation.cpp`
- `engine/src/script/lua/bind_stage_controller.cpp` (for `node:trigger_blink()` and gaze overrides)

**Decision Frontier Status:** Settled in `#1064` and [ADR 0029](../../adr/0029-stylized-viseme-lip-sync-mouth-arbitration-and-expressive-avatar-control.md) (implemented in `#1065`–`#1074`; V2 certified in `#1075`; per-vertex blink-safe `mouth_mask`, post-smoothing `PP` closure, playback-start Voice selection, `mouthPolicy: override | blend` without Character speech locking, `blinkPolicy`, Twink smoothing precedence with explicit `fadeMs: 0`, sparse gaze weights/`eyeOffsetDeg`, and Audio Asset Editor audition).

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
- **Dialogue Editor UI revamp & integrated speaking preview:** Dedicated overhaul of the Dialogue Editor's authoring UX (reusing `#1049`'s shared waveform component and `#1064`'s `FocusedPreviewPresenter` Character speaking audition seam for close-up and in-game playback/scrubbing once Dialogue schemas settle).
- **Screen-reader integration & image alt text:** Backend-neutral announcement stream, image alt text metadata, Web ARIA live region, and native OS accessibility bridges (AT-SPI, UIA, NSAccessibility, Android TalkBack).
- **Bare `Composition` activity launches:** Deferred from Phase 4 (currently thin wrapper `Stage`s host reusable `Composition` activities).
- **Built-in system Layout visual shell redesign:** Tracked in `docs/archive/reports/BUILT_IN_LAYOUT_AUDIT.md`.
- **Tracked engineering follow-ups:** `#839` (procedural 3D model test consolidation), `#840` (60 FPS aggregate VRM spring headroom).

<!-- not-in-repo: renderer_webgpu.cpp -->
