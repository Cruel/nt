# Spatial Presentation Runtime & Authoring Roadmap

**Status:** Active — Phases 1–4, the Room–Stage milestone, and Phase 5A are all accepted on `refactor/spatial-presentation`. Phase 1 (`#652`, `#653`–`#664`) retains its [certification ledger](../../architecture/certifications/spatial-final-certification.md) and implementation revision `4d2d4596f`. Phase 2 (`#677`, `#678`–`#687`) passed its [final certification](../../architecture/certifications/spatial-phase2-certification.md) on 2026-12-06, with native/fixture revision `0facd771e` and Web/editor qualification revision `37ce91373`; ADR `0005` is accepted. Phase 3 (`#718`, `#719`–`#725`, `#741`) is accepted on 2026-12-10 with native Fixture D, live portrait semantic replay (`af041e86e`), 15/15 WebGL2/WASM preview pixel parity (`24cff9921`), and CI Web/Android/Editor builds (`48525815672`) recorded in its [certification ledger](../../architecture/certifications/spatial-phase3-certification.md); ADR `0007` is accepted. Room–Stage Ownership, Continuity, Spatial Interaction & Transition Materials (`#727`, `#728`–`#736`) is accepted at implementation revision `c48bbc6de` with its [certification ledger](../../architecture/certifications/room-stage-certification.md) and ADR `0008` accepted. Phase 4 (`#748`, `#749`–`#756`, ADR `0010` accepted) is accepted at implementation revision `8e3519b0c` under the [reduced certification scope](../../architecture/certifications/spatial-phase4-certification.md) (`#757` closed as unnecessary). Phase 5A (`#758`, `#759`–`#767`) is accepted at certified implementation `68903b2b9` on 2026-12-11; its [V2 certification ledger](../../architecture/certifications/spatial-phase5a-certification.md) records all six witnesses, 1,910/1,910 native registrations, 44/44 Feature Lab Tests, Editor/Web qualification and matched rendering/history gates; ADR `0011` is accepted. Phase 5B (`#768`, `#769`–`#776`) is accepted at certified implementation `71cbab7f7` on `master` on 2026-12-11; its [V2 certification ledger](../../architecture/certifications/spatial-phase5b-certification.md) records the six-axis joint witness, 1,072/1,072 relevant native registrations, 44/44 Feature Lab Tests, Editor/Web qualification, matched 2D parity and idle DSP execution; ADR `0012` is accepted. Phase 5C remains a separate convergence boundary.
**Last updated:** 2026-12-11 (3D model/animation work organized into four focused specs, with explicit grilling and implementation dependencies; Phase 5A V2 accepted).

**Integration branch:** `refactor/spatial-presentation` is the long-lived base for the entire roadmap, including subsequent phases and the 3D track. Base implementation work on it and integrate independently green slices back into it. Phase acceptance closes the corresponding tracker issues and records the certified revision on this branch; it does not automatically merge the refactor into `master`. Keep `master` stable; promotion of the refactor to `master` requires a separate explicit decision.

## Purpose & How to Use This Roadmap Across Sessions

This document is the durable development handoff for NovelTea's transition to a unified spatial presentation runtime, expressive motion/typography stack, programmable stages, native editor viewport, and opt-in 3D capabilities.

It exists so that each upcoming spec can be grilled, specified, and ticketed in a **fresh conversation** with complete product context, settled architectural invariants, existing code seams, and concrete open design questions — without relying on prior chat history.

**Planning vocabulary:** A **track** groups related development directions; a **spec** is one cohesive grilling/specification and delivery boundary with its own implementation tickets and V2 certification owner; a **ticket** is an independently verifiable implementation slice (normally V1). Dependencies, not numbering, determine readiness. Retain historical Phase 1–5 labels and references for existing issues, ADRs and certification evidence, but organize new work into named specs rather than additional numbered phases. The 3D track uses spec identifiers 3DA–3DD; these are roadmap labels, not GitHub issue numbers.

### Starting a Fresh Session for an Upcoming Spec

When starting `grill-with-docs` for a spec whose design prerequisites are satisfied, point the agent at:

1. This file (`docs/rendering/plans/SPATIAL_PRESENTATION_ROADMAP.md`) — overall vision, spec boundaries, dependencies, seams, and the relevant pre-grilling decision frontier.
2. `CONTEXT.md` — canonical domain glossary.
3. `docs/adr/0003-spatial-presentation-runtime.md` — unified `Stage` / `Stage Node` architecture, identity, state/invariance, and Feature Contract vs. Feature Module invariants.
4. `docs/adr/0004-native-editor-viewport-authority.md` — native `FocusedPreviewPresenter`, `NOVELTEA_ENABLE_EDITOR_VIEWPORT`, speculative viewport drag transactions, and `CommandBus` / `Ctrl+Z` authority.
5. `docs/architecture/SPATIAL_STAGE_CONTRACTS.md` — implemented backend-neutral spatial contracts, math, `flatten`, `FeatureContractGraph`, and Room lowering status.
6. `docs/rendering/OVERVIEW.md` — implemented `RenderHost`, `RenderPassContext`, `RenderSurface` pool, and rendering contracts.
7. Spec-specific existing docs as noted below (e.g., `docs/rendering/ANIMATION_AND_TWEENING.md`, `docs/rendering/TEXT_IMPLEMENTATION.md`, `docs/architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md`).

Then run the standard loop: **`grill-with-docs` → `to-spec` → `to-tickets` → implement continuously green → update this roadmap with reality-driven adjustments → close parent spec**.

---

## Overall Product & Architectural Vision

Every phase in this roadmap serves five long-term goals:

1. **AI-First, Native-CLI-Authoritative Project Authoring:**
   Ordinary, clean, diffable YAML records (`records/rooms/`, `records/stages/`, `records/compositions/`, etc.) are validated, formatted, compiled, tested, and packaged by the native C++ `noveltea` CLI without graphics initialization or mandatory graphics system-library dependencies. Humans and AI agents author through the exact same canonical schemas, deterministic validation diagnostics, and `CommandBus` / native transaction boundaries. After Phase 2, the single public CLI gains optional offscreen focused rendering through the renamed private engine worker under [ADR 0006](../../adr/0006-single-executable-cli-rendering.md) and the [CLI rendering plan](CLI_RENDERING_PLAN.md).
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

- **Repository policies:** Strictly obey `docs/architecture/MODULE_BOUNDARY_POLICY.md` (zero `bgfx` or graphics dependencies in `noveltea_domain`, `noveltea_content`, `noveltea_runtime`, and backend-neutral presentation/authoring modules), `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md` (no C++ exceptions, no compiler RTTI), and `docs/architecture/SCHEMA_VERSION_POLICY.md` (single current schema version, atomic producer/consumer/fixture updates across `cmake/schema_version_policy/contracts.tsv`, strict fail-closed rejection with no legacy fallback decoders). The graphics-free CLI link-closure gate remains in force after Phase 2; ADR 0006 extends the existing private engine worker, not the public CLI's engine link closure.
- **Three-tier `Stage Node` identity:** Every mounted node distinguishes (1) immutable `AuthoredStageNodeId` (record + node path), (2) durable restorable `StageNodeKey` / `SavedStageNodeKey` (`PresentationOwner` projected via `SavedPresentationOwner` remap and `Shell` exclusion rules + `StageMountSlotId` + ordered `Composition` instance paths + terminal node path), and (3) live monotonic `StageOccurrenceId` (preserved across same-mount recomposition, invalidated immediately on unmount/remount).
- **Four-tier state separation:** Immutable Authored Definition → Mounted Instance (`StageOccurrences`) → Authoritative saveable `Desired Presentation State` → `Disposable` Evaluated/Realized State. Permanent mutations from controllers or editor drags never mutate authoritative state synchronously during rendering; they commit only through queued `RuntimeCommandGateway` or Editor `CommandBus` transactions.
- **Explicit dual coordinate spaces & multi-Stage composition:** Each `Stage` is spatially homogeneous (`2D Canvas` Y-down reference frame with `PresentationPlane` + integer painter order + `zpos`/`zzoom` parallax, or `3D World` right-handed Y-up 1 unit = 1 meter with hardware depth testing for opaque geometry and far-to-near sorting for transparent/billboarded content). Multiple Stage outputs compose bottom-to-top into the viewport; `Room` `stages:` list order is the sole stacking order.
- **Single pose ownership for `Camera`:** `Camera` is a `Stage Node` attachment whose pose comes solely from its owning node's `Transform` (no duplicate camera position/orientation store), paired with `Canvas2D`, `Orthographic3D`, or `Perspective3D` projection. For `Canvas2D` cameras, `transform.position: [0, 0, 0]` centers the reference canvas (XY is pan offset from center).
- **Atomic all-or-nothing publication & `AssetLease<T>` safety:** Every `Stage` and Feature Module honors `MandatoryAssetGate`, atomic candidate-to-published swaps, and candidate/current/predecessor `AssetLease<T>` retention. Early or late resource failure leaves previously committed pixels, interaction state, and leases intact.
- **Bounded `Render Surface` DAG:** `RenderHost` owns a bounded generational `RenderSurfacePool` (color-only for `2D Canvas`; opt-in color+depth for `3D World`), one logical producer per surface per frame, validated acyclic producer-before-consumer pass scheduling, premultiplied-alpha compositing, and centralized `RenderHost::surface_uv` / `RenderPassContext::set_camera` backend adaptation.
- **Unbroken regression baseline:** `tests/projects/feature-lab` remains 100% green throughout the transition (unchanged in Phases 1–2; in Phase 3, each Feature Lab contract changes atomically in its owning ticket under `SCHEMA_VERSION_POLICY.md`, with typography in #720, the text Material ABI in #721, and BBCode v1 in #722. The fixture retains its behavioral coverage), and ordinary 2D projects must maintain parity against the pinned pre-refactor 2D baseline in `docs/architecture/certifications/spatial-2d-baseline.md`.

---

## Roadmap Overview & Dependency Map

```mermaid
flowchart LR
    classDef done fill:#1b4332,stroke:#52b788,stroke-width:2px,color:#ffffff
    classDef active fill:#1d3557,stroke:#457b9d,stroke-width:2px,color:#ffffff
    classDef next fill:#2b2d42,stroke:#8d99ae,stroke-dasharray: 5 5,color:#edf2f4

    P1["<b>Phase 1 — ACCEPTED (#652)</b><br/>Unified Stage / Stage Node Runtime<br/>Native Editor Viewport (#653–#662)<br/>Correctness + certification (#663–#664)"]:::done

    CLEANUP["<b>Post-Phase-1 Cleanup — CLOSED (#665–#666)</b><br/>bgfx submission / surface execution<br/>Stage feature realization"]:::done

    P2["<b>Phase 2 — ACCEPTED (#677/#687)</b><br/>MotionTrack (ATL/Timelines) · ReactiveDrivers<br/>Rich Composition Contracts & Editor UI<br/>Native Room cutover / WebGL2 deletion"]:::done

    P3["<b>Phase 3 — ACCEPTED (#718/#741)</b><br/>Hybrid R8 SDF/Grayscale · typography.yaml<br/>Per-Glyph Shaders · Modern BBCode v1<br/>Stage Text Attachment & Text Style"]:::done

    RS["<b>Room–Stage — ACCEPTED (#727/#736)</b><br/>Inline Stages · Continuity · Reachability<br/>Unified Masks · Drop Surfaces<br/>Transition Materials &amp; Legacy Retirement"]:::done

    P4["<b>Phase 4 — ACCEPTED (#748/#756)</b><br/>Stage Controller · DesiredMountedStage<br/>Modal Stage Activity · Mock Outcomes<br/>CPU Spatial Clickability (#749–#756)"]:::done

    subgraph T3D["3D & Rich-Media Track — model specs"]
        D3A["<b>3DA — SPECIFIED</b><br/>Model Foundation · Static glTF · Node Animation"]:::next
        D3B["<b>3DB — Lighting & Materials</b><br/>Lights · Stylized Shading · Shadows"]:::next
        D3C["<b>3DC — Animated Models</b><br/>Skinning · Morphs · Playback"]:::next
        D3D["<b>3DD — Humanoid Characters</b><br/>VRM/VRMA · Gaze · Spring Bones · IK"]:::next
        D3A --> D3B --> D3D
        D3A --> D3C --> D3D
    end

    P5A["<b>Phase 5A — ACCEPTED (#758/#767)</b><br/>Player Profiles · Settings V1 · Input Actions<br/>Rollback · Auto/Skip/Hide · Dialogue Window"]:::done

    P5B["<b>Phase 5B — ACCEPTED (#768/#776)</b><br/>miniaudio DSP Filters &amp; Ducking<br/>Intro/Loop · Seek · Speech Signal"]:::done

    P5C["<b>Phase 5C — AFTER 5A &amp; 5B</b><br/>Canonical Sparse Dialogue/Scene YAML<br/>Inline [icon] · Reference Fixture G"]:::next

    P1 --> CLEANUP --> P2 --> P3 --> RS --> P4
    P4 --> P5A --> P5C
    P4 --> P5B --> P5C
    CLEANUP --> D3A
```

| Spec / historical phase | Tracking | Prerequisite | Core Focus | Primary Exit Proof |
|---|---|---|---|---|
| **Phase 1** | `Cruel/nt#652` (`#653`–`#664`) | None *(accepted)* | Unified `Stage`/`Stage Node` runtime, `RenderHost`, `2D Canvas` (`zpos`/`zzoom`/`flatten`), `3D World` tracer bullet + diegetic `LayoutSurface`, `sc2:` save cutover, `ViewportEditOverlay`, internal Lua probe, zero legacy 5-family runtime. | Unchanged `feature-lab` 100% green, YAML-authored Fixtures A & B with rendered-pixel assertions, 2D perf parity vs. `#653` baseline (`docs/architecture/certifications/spatial-reference-fixtures.md`), legacy 5-family runtime deleted; final review fixes and certification complete. |
| **Post-Phase-1 cleanup** | `#665` → `#666` | Phase 1 certified on the integration branch and closed (`#652`) | Deepen bgfx geometry submission/surface execution/composition, then Stage feature realization with one publication authority. | Reduced coupling, preserved ownership and interfaces, pixel/performance parity and six-library policy. |
| **Phase 2** | `#677` (`#678`–`#687`), accepted | Phase 1 (`#652`); cleanup `#665`–`#666` | Seekable `MotionTrack` (ATL/timelines/stagger/presets), non-seekable `ReactiveDriver`s, rich `Composition` contracts (`inputs`/`signals`/bindings/overrides/scrubbable preview/editor UI), native Room Edit cutover & deletion of Room WebGL2 mirror. | [Certification passed](../../architecture/certifications/spatial-phase2-certification.md): A/B/C fixtures, six-axis invariance, native Room cutover, matched-host performance and editor/platform regression. |
| **Phase 3** | `Cruel/nt#718` (`#719`–`#725`, `#741`), accepted | Phase 2 (`#687`) & Linux CLI rendering (`#716`); `#724` also gated by `#715` | Single-file `typography.yaml` (`Font Family` & `Text Style`), hybrid `R8` subpixel-X grayscale + FreeType SDF atlas, 5-attribute per-glyph `active-text` shaders, atomic BBCode v1, Stage `Text` attachment. | Rendered-pixel Reference Fixture D across Latin/CJK/RTL, Stage `Text` in `2D Canvas` and `3D World`, migrated `feature-lab` 100% green, font-coverage CLI validation & `noveltea render text-style`, 15/15 WebGL2/WASM preview pixel parity, ADR `0007` accepted. |
| **Room–Stage Milestone** | `Cruel/nt#727` (`#728`–`#736`), accepted | Phase 3 certification (`#725`, which includes `#715` & `#716`) | Inline Room Stage shortcut & atomic legacy Room spatial retirement, Stage `continuity: room-local \| continuous` + `ContinuousStagePresentationOwner`, Stage-wide presence + three-state `Reachability`, decoupled Character appearances, layered pure `resolve` hooks, `ShaderRole::Transition` + `CameraBlend`/`CameraTrack`, unified 2D/3D `Input Region` masks (`hitTolerance` + `HotspotOverlay`), unified 2D/3D `Drop Surface`s, `RoomEditor`/`StageEditor`/`Hotspot Focus` cutover. | Rendered-pixel Reference Fixture E across inline 2D & continuous multi-Room 2.5D/3D sets, migrated `feature-lab` 100% green, `#653` 2D perf parity, `#684` legacy parity backlog retired, ADR `0008` accepted. |
| **Phase 4** | `Cruel/nt#748` (`#749`–`#756`), accepted | `#736` (accepted; gate satisfied) | Mount-owned Lua `Stage Controller` (isolated presentation-side `ScriptRuntime`, split Ambient batched vs. Activity read-only authority, bounded `spawn_*` + disposable SFX), Session-wide `DesiredMountedStage` overlays, single-owner viewport-mounted modal `Stage Activity` (`run-stage-activity`, pre-entry checkpoint, `CausalBarrier`), headless `stage-activity-outcome` mocks, three-state CPU spatial clickability verification + test-run warnings, Neutral/Play/Paused Preview & Editor Workbench. | Permanent Reference Fixture F (3D corner compass, modal 3D/2D `Stage Activity` live + Replay + Rollback + mock parity, three-state clickability + fault quarantine), six-axis invariance, `feature-lab` 100% green, `#653` `--check-phase4-gates` parity, ADR `0010` accepted. |
| **3DA — Model Foundation** | `Cruel/nt#777` (`#778`–`#786`; [MODEL_FOUNDATION_SPEC.md](MODEL_FOUNDATION_SPEC.md)) | Phase 1 (`#652`) and cleanup `#665`–`#666` (closed); no Phase 5 completion gate | Static glTF Model Assets, model-local transforms and rigid animation, native CLI and editor tooling. | Permanent `model-reference` fixture (`#786`), dependency admission, `model-3d`/`model-3d-ozz` gating, deterministic playback and native/Web/Android parity. |
| **3DB — Lighting & Materials** | TBD *(later grilling)* | Stable, substantially implemented 3DA geometry/material contracts | Lights, stylized materials, bounded glTF shading and optional shadows. | Representative lit scene witnesses, render pass correctness, platform and 2D parity. |
| **3DC — Animated Models** | TBD *(later grilling)* | Stable, substantially implemented 3DA hierarchy/animation contracts | Skinning, morph targets, playback/blending and Character Presentation Profiles. | Animated model and expression witnesses, six-axis invariance and bounded resource cost. |
| **3DD — Humanoid Characters** | TBD *(later grilling)* | Stable, substantially implemented 3DB/3DC contracts | VRM/VRMA, retargeting, MToon, gaze, spring bones, IK and advanced character motion. | Representative humanoid assets, explicit extension coverage and animation/character integration witnesses. |
| **Phase 5A** | `Cruel/nt#758` (`#759`–`#767`), accepted | Phase 4 (`#756`, accepted) | Multi-profile `Player Profile` isolation & typed `PlayerProfileState`, atomic `RuntimeUserSettings` V1 expansion (5 audio bus volumes, playback prefs, purpose-aware `voiceLocale`, override-only `Input Action`s), bounded in-memory `Rollback`/`Rollforward` + `Quicksave`, `Hide UI`/`Auto-Advance`/`Skip` (`[pause lock]` seen/unseen), dedicated `SystemLayoutRole::Dialogue` & retained `Dialogue Window`, Android/mobile gestures, Editor workbench & headless CLI tests. | V2 gate `#767`: cross-feature witness matrix (Profile switch × pending saves, repeated-line Rollback × completed `Stage Activity`, mixed localized/Lua `Dialogue Window`, active voice + input arbitration), migrated `feature-lab` 100% green, Web/WASM smoke, `#653` 2D parity + long-history witness, ADR `0011` accepted. |
| **Phase 5B** | `Cruel/nt#768` (`#769`–`#776`) | Phase 4 (`#756`, accepted); Wave 2 `#771`/`#772` also gated on `#761` (`#766` already closed) | Owner-scoped `Audio Filter` DSP (`HPF → LPF → Reverb`, parallel wet-to-wet order crossfade, deterministic Freeverb, isolated `UiSound`), orthogonal smooth bus ducking (`0 → 1` / `1 → 0`), continuous streamed `audioLoop` + `startMs` + generation-tagged `Disposable` `audio.seek` + `128 MiB` PCM-budgeted Electron waveform scrubber, unified speaker-attributed `Speech Signal` (`auto \| voice \| text`) for `CharacterAutomaticSpeaking` & `speech-reactive` `Reactive Driver`. | V2 gate `#776`: minimal synthetic joint 6-axis fixture (pinning integrated Phase 5A `#763` Rollback × 5B DSP/loop reconstruction), audio-enabled idle-DSP probe + matched `#653` 2D parity, extended Web/WASM smoke, migrated `feature-lab` 100% green, ADR `0012` accepted. |
| **Phase 5C** | TBD *(grill after 5A & 5B schemas land)* | Phases 5A & 5B | Canonical normalized sparse Dialogue/Scene YAML shorthands (shared by CLI, `noveltea format`, and Editor), inline `[icon]` in `ActiveText` / BBCode v1 (`TextEngine` + `FeatureContractGraph`), `feature-lab` & Agent Kit alignment. | Permanent **Reference Fixture G** exercising the complete commercial VN loop (5A + 5B + `[icon]`) authored in canonical sparse YAML, plus format round-trip and `#653` 2D parity verification. |

---

## Detailed Plans & Pre-Grilling Frontiers

**Inter-phase CLI rendering initiative:** Complete [#707 and the Linux CLI rendering plan](CLI_RENDERING_PLAN.md) (`#716` Linux production qualification) after Phase 2 certification (`#687`) and before Phase 3 implementation (`#719`, `#720`). Phase 3 grilling/specification may overlap. `#715` (native editor focused-preparation migration, blocked by `#716`) gates Phase 3's Electron Typography & Stage Text editor ticket (`#724`), while `#717` (Windows/macOS rendering) remains an independent follow-up. New Feature Contracts and Feature Modules extend canonical focused preparation/realization and relevant focused-render witnesses, not CLI-specific traversal. Phase 4 defines static controller semantics. Preserve historical Phase 1/2 certification evidence.

### Phase 1 — Unified Spatial Stage Foundation & Native Editor Viewport (`Cruel/nt#652`)

**Status:** Accepted and closed at implementation revision `4d2d4596f` on `refactor/spatial-presentation`. The [final certification ledger](../../architecture/certifications/spatial-final-certification.md) records the pinned 2D trials, real-player fixtures, cold Feature Lab, platform/package and native/editor verification at their original tested revisions, final affected tests, and maintainer acceptance with explicit limitations. ADRs 0003/0004 accepted. #669 remains open as a performance optimization, not a Phase 1 blocker.
- **Completed (`#653`–`#662`):**
  - `#653`: Pinned pre-refactor 2D baseline (`docs/architecture/certifications/spatial-2d-baseline.md`, `scripts/spatial-2d-baseline.py`) and extracted `RenderHost`, `RenderPassContext`, and generational `RenderSurfacePool` with acyclic pass scheduling.
  - `#654`: Backend-neutral `Stage`, `Stage Node` (three-tier identity), `spatial_math` (Euler YXZ → quaternion SLERP, `Canvas2D`/`Orthographic3D`/`Perspective3D` cameras, ray/canvas picking), Phase 1 evaluation ceiling, minimum `Composition` (bounded depth/cycle checks), and shared `FeatureContractGraph` with automatic `spatial-3d` derivation.
  - `#655`: `RoomStageProjection` lowering all legacy Room/Scene families + programmatic Room `stages:` mounts into `StageSnapshot` with a tested one-way in-memory bridge, detached Scene lifecycle handling, and semantic hotspot replay decoupling.
  - Cross-wave hardening (`bdf8a761d`, `37159b35f`, `f8d9e9c57`, `8dee0b6f2`, `e0bdcb777`, `f5e144c84`): `CanvasGridMesh` + `flatten` + `flatten_material` contract & `FeatureContractGraph` traversal, `projection_for_clip_depth` + `RenderPassContext::set_camera`, opt-in `RenderHost::create_color_depth_surface`, centralized `RenderHost::surface_uv`, atomic `LayoutRealizer` admission, Canvas2D `InputRegion` dispatch, spatial-reference validation, `FeatureContractGraph` runtime-demand/residency wiring, and commit-critical Canvas flatten failure propagation.
  - `#656`: `StagePresentationBackend` (`2D Canvas`), `zpos`/`zzoom`/`flatten`, atomic publication & `AssetLease<T>` safety, `StageTransitionBackend`, authoritative collapsed operations, and V1 `save-file` codec + `sc1:` → `sc2:` Save Contract cutover.
  - `#657`: Canonical `records/stages/<id>.yaml`, `records/compositions/<id>.yaml`, Room `stages:` mounting, `spatial-3d` under `requiredFeatures`/`compiledFeatures`, native `compiled-project-features` export admission, and headless CLI link-closure verification.
  - `#658`: `3D World` Feature Modules (`Mesh` box/plane, `Perspective3D`/`Orthographic3D`, billboards, depth-occluded ray picking), cross-space multi-Stage composition, diegetic RmlUi `LayoutSurface` (`Render Surface` → `Material`, UV input, hover `cursor: none`, `pointer_leave`), and player `spatial-3d` advertisement.
  - `#659`: Generalized `FocusedPreviewPresenter` (`Stage`, preserving frozen Room Edit `roomResolution` acknowledgments), exact elapsed-time tween sampling in `TweenService`, and `DevtoolsStageSnapshot` + Trace routing, retiring preview/devtools bridges (`561aa117f`, `bd4c7a89d`, `8f304fd89`).
  - `#660`: Internal test-only Lua node-ergonomics probe (`tests/script/stage_lua_probe.hpp`) validating handles, transient spawns, hit events, stale-handle rejection, queued `RuntimeCommandGateway` mutations, pause clocks, and teardown/persistence isolation (`e33c811eb`).
  - `#661`: CMake-gated `ViewportEditOverlay` (`NOVELTEA_ENABLE_EDITOR_VIEWPORT`, verified `OFF` and absent from release `noveltea-player` symbols), same-frame 2D/3D local gizmos + workspace cameras (`apps/editor_preview/viewport_edit_overlay.{hpp,cpp}`, `viewport_edit_bridge.cpp`) on writable `records/stages/<id>.yaml` nodes (nested `Composition` children read-only), speculative drag → `CommandBus` commit (`editor/src/renderer/preview/stage-viewport-transaction.ts`, `StageEditor.tsx`), stale-revision rejection, mid-drag `Ctrl+Z` cancel-then-undo, and Edit-only iframe shortcut gating (`editor/src/shared/editor-shortcuts.ts`) (`a1c241afc`, `d76401a54`, `06fd2da9e`).
  - `#662`: Deleted the legacy 5-family `RuntimePresentationSnapshot` vectors and both legacy world/transition backends; certified all 13 variants of YAML-authored **Fixture A (`tests/projects/spatial-reference-a`)** and **Fixture B (`tests/projects/spatial-reference-b`)** with 71 rendered-pixel assertions, cursor checks, dynamic command schedules, unchanged `feature-lab` (43 authored tests), and verified 2D performance parity against `#653` (spatial passes dropped 14 → 4; 0 depth allocations; 0 unchanged rebuilds; `docs/architecture/certifications/spatial-reference-fixtures.md`, `5306ebeec`).

**Completed Phase 1 closure gates (historical scope):**
- `#663`: Repair direct Canvas atomic admission/submission without extra happy-path 2D passes or targets; reject unsupported World3D Materials during backend-neutral validation without excluding reusable Canvas Compositions; fix native editor multi-output picking on misses without applying gameplay input eligibility. Require regressions proving prior pixels, revision, interaction state and leases survive rejection. The reservation mechanism is an implementation decision, not just a capacity check.
- `#664`: Complete outstanding authoring/CLI and full editor verification, rerun affected Fixture A/B and pinned 2D parity witnesses, record manual acceptance separately, document legitimate exclusions and exact tested SHA, accept ADRs 0003/0004, close #661 and certify/close #652 on `refactor/spatial-presentation`. Local build-cache changes originally in `531a846b5`, `7d1d6e66e` and `cfd85e5eb` have already landed separately on master as `ef48d3745`, `d5e89d008` and `c4c4c3b6d`; the spatial branch inherits them without duplicate commits. Preserve the new narrative CLI commits inherited from master during final verification. No merge to master is part of this gate.

**Required post-Phase-1 cleanup (after #652 closes, before Phase 2 implementation or new 3D attachment realization):**
- `#665`: Replace `bgfx_quad_batch.cpp` with the private `GeometrySubmission`, indexed World mesh submission, `StageSurfaceExecutor` and `WorldComposition` seams over the existing `RenderHost`. See the [rendering overview](../OVERVIEW.md#spatial-presentation-foundation) for ownership and interfaces and the [cleanup certification ledger](../../architecture/certifications/spatial-bgfx-module-cleanup.md) for parity and policy evidence.
- `#666`: Centralized `StagePresentationBackend` publication/lifecycle with private Canvas, World, shared Sprite and LayoutSurface realizers. See [Stage realization ownership](../OVERVIEW.md#stage-realization-ownership) for the actual module boundaries and the [cleanup certification ledger](../../architecture/certifications/spatial-stage-module-cleanup.md) for verification evidence. Keep one resource/playback owner per occurrence/attachment across outputs and one atomic publication authority. Preserve the separate backend-neutral Feature Contract graph.
- Judge both tickets by interface depth, locality, explicit state ownership, tests, pixels and performance, not file count. Preserve the six production libraries, existing dependency policy and authored/save/protocol contracts. Avoid speculative generic registration frameworks and duplicate evaluation/resource ownership.
- **Incremental host debt:** Extract cohesive stateful owners from `engine.cpp` (e.g. StageFramePresenter, SpatialInputRouter, LocaleChangeCoordinator, GameResourceBinding) only where a narrow interface and state ownership genuinely reduce coupling. #666 does not require these extractions; no separate mandatory host ticket or mechanical Impl fragmentation. Defer broad `engine.cpp`, `spatial_stage.cpp` and `stage_transition.cpp` decomposition until Phase 2 MotionTrack, ReactiveDriver and Composition design establishes the appropriate seams. Phase 2 grilling/specification may overlap cleanup, but implementation waits for #666.

**Realized Phase 1 Seams & Carry-Forward Notes (Input for Phase 2 / 3D Track):**
- **Residual shared helper filenames:** Legacy 5-family runtime fields and backends are removed; `engine/include/noveltea/world_presentation.hpp` / `world_transition.hpp` remain only as thin shared resource-resolver and transition-plan helper types (`AssetWorldPresentationResourceResolver`, `WorldTransitionScenePlan`).
- **Lowered legacy Sprite motion on `core::Visual`:** `core::Visual` (`engine/include/noveltea/core/spatial_stage.hpp`) carries `SpriteTrack`, `SpriteOscillation`, and `scroll_per_second` for legacy Character/Environment lowering — Phase 2 should decide explicitly whether `MotionTrack` subsumes and retires these or coexists with them.
- **Built-in `Mesh::material` & `LayoutSurface` resolution:** `core::Mesh::material` is reserved in the data model, while the built-in primitive mesh path currently supports raster `texture` + tint and fails closed on authored World Materials (diegetic panel shaders run via `LayoutSurface::material` in panel UV space). `LayoutSurface` currently allocates offscreen `RenderSurface`s at `full_viewport` (`engine/src/stage_layout_surface_realizer.cpp`) rather than an authored logical size/aspect ratio.
- **ADR acceptance:** `docs/adr/0003-spatial-presentation-runtime.md` and `docs/adr/0004-native-editor-viewport-authority.md` are accepted with Phase 1 closure.
- **Authoring performance (#669):** Transform release still incurs a full acknowledgment/graph/preview publication handoff. Keep the native authority and correctness guarantees; optimize the shared path and decouple speculative interaction before substantial Phase 2 authoring work.

---

### Phase 2 — Declarative Motion (`MotionTrack`), `ReactiveDriver`s, Rich `Composition`s & Full Room WebGL2 Deletion

**Status:** Accepted on 2026-12-06 (#677/#687). The [certification ledger](../../architecture/certifications/spatial-phase2-certification.md) records the tested revisions, mandatory regression witnesses and performance evidence. The following design frontier is retained as historical context; comprehensive legacy Room parity was explicitly deferred.

**Primary Goals:**
1. Give authors and AI agents Ren'Py-ATL-class declarative animation and reusable animated spatial components without writing Lua for routine motion.
2. Finish the editor viewport cutover started in ADR `0004` by moving legacy flat-2D Room editing onto `ViewportEditOverlay` and deleting the duplicate TypeScript/WebGL2 Room renderer.

**Planned Scope:**
- **Seekable `MotionTrack` (`f(t)`):**
  - Pure, deterministic, scrubbable declarative timelines targeting `Stage Node` transforms, visibility/opacity, and `Material Parameter`s.
  - Keyframes, easing curves, sequential/parallel composition, child stagger, looping/ping-pong, and reusable motion presets.
  - Plugs into the reserved `MotionTrack` evaluation slot between Desired Override and Finite Operations / Disposable layers, supporting explicit **replace** vs. **additive** composition (so ambient breathing/bobbing composes cleanly atop Scene moves without fighting).
  - Deterministic preview scrubbing at any timestamp `t`, clean semantic Skip behavior, and `Gameplay` vs. `UnscaledPresentation` clock policy.
  - Specify editor timeline authoring for Stage Nodes and Compositions: track/property selection, keyframe editing, easing, reusable presets, playback and scrubbing against the native presentation authority. Keep the serialized authoring contract convenient for AI agents and do not introduce a separate editor-only animation model.
- **Non-Seekable Stateful `ReactiveDriver`s:**
  - Continuous, reactive presentation feel (pointer-follow parallax, smooth-damp, spring lag, subtle breathing/drift) implemented strictly as `Disposable` evaluation state.
  - Resets cleanly on Save/Load and Rollback, snaps neutrally during static timeline scrubbing, and never leaks into Save state or undermines deterministic semantic Replay.
- **Rich `Composition` Contracts & Authoring UI:**
  - Extend Phase 1's minimal `Composition` subtrees (`records/compositions/<id>.yaml`) with typed **`inputs`** (parameters bound to node transforms, visuals, materials, or `MotionTrack`s) and **`signals`** (typed events emitted outward to owning Rooms/Stages/Scenes).
  - Support authored per-instance overrides on `Composition` mounts (including viewport editing of exposed/instance overrides, lifting Phase 1's read-only constraint on Composition children where allowed by the Composition contract).
  - Focused, scrubbable `Composition` preview in `FocusedPreviewPresenter` and dedicated Composition authoring/timeline inspection UI in the Electron editor.
  - Define how authors expose typed inputs and signals, bind them, inspect instances and edit permitted overrides in the Stage hierarchy; preserve the distinction between editing a shared Composition definition and one mounted instance. Basic record creation, direct Stage Node editing and Room Stage mount-list management are Phase 1 authoring usability prerequisites, not substitutes for the richer Phase 2 workflow.
- **Complete Legacy Room Edit Cutover & WebGL2 Deletion (ADR `0004` Completion):**
  - Retain native implicit Room preview and basic editing via `ViewportEditOverlay` + `CommandBus`. Comprehensive legacy per-target visual/manipulation parity is deferred; see the separate Room–Stage design frontier below.
  - Specify the unified Room authoring experience for implicit legacy Canvas presentation and explicit ordered Stage mounts: how the Room viewport previews the complete stack, selects a mounted Stage or semantic Room target, and navigates to the owning Stage or Composition for edits. Preserve Room gameplay ownership, independent Stage coordinate spaces, mount identity and list-order stacking; avoid duplicating the native renderer or creating a second transform authority.
  - Delete `AUTHORING_WEBGL_RENDERER`'s Room presentation mirror (retaining minimal WebGL2 only for isolated Material preview swatches if still justified) and remove legacy `roomResolution` bridge metadata once no consumer depends on it.

**Phase 1 Seams & Existing Docs to Read Before Grilling:**
- `engine/include/noveltea/core/spatial_math.hpp` (`evaluate_transform` layered precedence) and `engine/include/noveltea/core/spatial_stage.hpp` (`Composition`, `StageDesiredState`, `Visual` with `SpriteTrack` / `SpriteOscillation`).
- `docs/rendering/ANIMATION_AND_TWEENING.md` (`TweenService` exact elapsed-time sampling from `#659` and Twink handle/timeline notes).
- `docs/adr/0004-native-editor-viewport-authority.md`, `apps/editor_preview/viewport_edit_overlay.{hpp,cpp}`, `apps/editor_preview/viewport_edit_bridge.cpp`, `editor/src/renderer/preview/stage-viewport-transaction.ts`, `editor/src/renderer/editors/stages/StageEditor.tsx`, and `editor/src/shared/editor-shortcuts.ts`.

**Pre-Grilling Decision Frontier for Phase 2:**
1. **`MotionTrack` authoring & storage model:** Standalone `records/motions/` reusable records vs. inline tracks on `Stage`/`Composition` vs. both? How should presets and stagger be expressed cleanly for AI agents?
2. **Evaluation precedence & interaction with `FinitePresentationOperation`s:** Exact ordering and blend math (especially additive rotation via quaternion multiplication vs. Euler deltas, and whether a finite Scene move replaces or composes with a looping `MotionTrack`).
3. **Save/Rollback classification of playing `MotionTrack`s:** Which `MotionTrack`s are reconstructible from `Desired Presentation State` (e.g., active looping ambient track identity, discarding elapsed phase as `Disposable`) vs. finite one-shot operations managed by `PresentationCoordinator`?
4. **Disposition of lowered `core::Visual` motion fields:** Should `MotionTrack` subsume and retire `SpriteTrack`, `SpriteOscillation`, and `scroll_per_second` on `core::Visual`, or should legacy Character/Environment lowering continue using them alongside `MotionTrack`?
5. **`ReactiveDriver` vocabulary & replay guardrails:** Exact v1 driver set (e.g., `pointer-parallax`, `spring`, `smooth-damp`) and strict static check preventing reactive drivers from directly gating gameplay state without semantic replay decoupling.
6. **`Composition` `inputs`/`signals` type system & instance overrides:** Reuse NovelTea's `State Shape` / `PersistableValue` types? Can a Stage mount override arbitrary child paths or only declared `inputs` + explicit instance transform?
7. **`Twink` / `TweenService` upgrade boundary:** Does `MotionTrack` evaluate pure `f(t)` directly using Twink's easing curves (making scrubbing trivial), or does it need the Twink handle improvements noted in `docs/rendering/ANIMATION_AND_TWEENING.md`?
8. **Legacy Room Edit parity bar (revised 2026-12-06):** Native cutover, basic edit safety and explicit mount selection/navigation remain required; comprehensive legacy viewport parity is deferred to the Room–Stage design frontier.
9. **Unified Room/Stage/Composition authoring boundaries:** What belongs in the Room's complete-stack viewport versus the dedicated Stage or Composition editor? How do selection, navigation, mount identity, shared-definition edits and per-instance overrides behave across these surfaces? Which legacy Room fields remain convenience authoring paths? Keep basic Phase 1 creation and ordered mount management separate from this design question.
10. **Timeline and rich Composition UX:** Which motion and binding operations require first-class editor controls, how do users target tracks and expose inputs/signals, and what is the minimum usable native scrubbing/inspection workflow? Agree on the scope during grilling before specifying the Phase 2 implementation.

---

### Phase 3 — Expressive Typography (`TextEngine` Upgrades), Per-Glyph Shaders, Modern BBCode v1 & Stage `Text` Attachment (`Cruel/nt#718`)

**Status:** Accepted 2026-12-10 (`#718`, `#719`–`#725`, `#741`) on `refactor/spatial-presentation`, with native Fixture D, release performance, live portrait semantic replay (`af041e86e`), 15/15 WebGL2/WASM preview pixel parity (`24cff9921`), and CI Web/Android/Editor builds (`48525815672`) [recorded in the Phase 3 ledger](../../architecture/certifications/spatial-phase3-certification.md). ADR `0007` (`docs/adr/0007-typography-sdf-and-text-shader-contract.md`) is accepted.

**Primary Goals:**
1. Upgrade NovelTea's engine-owned `TextEngine` to crisp, publication-grade typography across DPI scales, scripts, and dialogue effects.
2. Unify Stage Node `Text` attachments (`2D Canvas` and `3D World`) and dialogue/UI rich text (`ActiveText`) over shared `Font Family` and `Text Style` definitions (`typography.yaml`) and 5-attribute per-glyph `active-text` shaders.

**Planned Scope:**
- **`TextEngine` & Hybrid `R8` Atlas Upgrades (`#719`, `#721`):**
  - Real `Font Family` weight/italic face resolution (replacing legacy double-pass bold, quad italic shear, and `_`/`-` decoration workarounds with FreeType synthetic embolden/oblique fallback and font-metric decoration quads).
  - Hybrid `R8` atlas (8 MiB soft budget with frame-pinned LRU eviction): 4-phase quantized physical subpixel-X grayscale (`FT_RENDER_MODE_NORMAL`) for unstyled 2D text `<= 32px` + canonical 48px / 8px-spread FreeType SDF (`FT_RENDER_MODE_SDF`) for outlined, shadowed, glowing, scaled/rotated, `[fx]`-shaded, large, and `3D World` text, plus HarfBuzz OpenType feature tags.
- **Native SDF Styling & Per-Glyph Shader Contract (`#721`):**
  - Native SDF outline/glow within spread + dedicated offset shadow quad pass, shared SDF helpers in `noveltea_shader.sc`, upgraded 5-attribute `active-text` vertex ABI with normalized `0..1` per-cluster `glyph_reveal_progress`, and 10 built-in `active-text` Material presets.
- **Single-File `typography.yaml` & Atomic Modernized BBCode v1 (`#720`, `#722`):**
  - Consolidate `Font Family` and `Text Style` (acyclic `extends`, `localeOverrides`, `openTypeFeatures`, native styling, default Material) into optional root `typography.yaml`, atomically removing `project.yaml` `settings.text`.
  - Atomically retire legacy `TextEffect` enum and legacy single-letter tags (`[a]`, `[bc]`, `[bs]`, `[c]`, `[d]`, `[f]`, `[mat]`, `[o]`, `[p]`, `[s=38]`, `[x]`, `[y]`) and the link semantics of `[[label|id]]` in favor of strict BBCode v1 (`[b]`, `[i]`, `[u]`, `[s]`, `[style=]`, `[font=]`, `[size=]`, `[color=]`, `[fx=]`, `[obj=]`, `[pause <dur> lock?]`, `[wait]`, `[page <dur>?]`, `[nw]`, `[fast]`, `[speed]`, `[[`/`]]`) with `Disposable` `ActiveTextPlayback` pacing and `feature-lab` migration.
- **Stage `Text` Attachment, Editor Workbench & Certification (`#723`–`#725`):**
  - First-class `Text` attachment on `Stage Node` across `2D Canvas` (`zpos`/`zzoom`/`flatten`) and `3D World` (`pixelsPerMeter`, planar and `y_axis`/`full` billboards), wired into `Motion Track` (`textReveal`), closed `Composition Contract` bindings (allowlisted `TextStyle` IDs + literal plain-text `String`), `FeatureContractGraph`, `noveltea render text-style <id>`, Electron **Typography** editor tab, and permanent **Reference Fixture D**.

---

### Room–Stage Ownership, Continuity, Spatial Interaction & Transition Materials (`Cruel/nt#727`)

**Status:** Accepted 2026-12-09 at implementation revision `c48bbc6de` on `refactor/spatial-presentation` (`#727` / `#736`). The [certification ledger](../../architecture/certifications/room-stage-certification.md) records Fixture E, matched 2D parity, Feature Lab and A–E witnesses, native Debug qualification across runs, Release/WASM builds, and explicit limitations (Release CTest excluded at maintainer direction). ADR `0008` is accepted. This does not close the separate Phase 3 platform gate `#741` or merge the refactor into master.

**Primary Goals:**
1. Establish `Stage` as the sole spatial presentation primitive and `Room` as the narrative context and interaction lens over an ordered `stages:` stack—retiring legacy parallel Room spatial fields and `#684`'s deferred legacy Room Edit parity backlog atomically while keeping single-file 2D VN authoring effortless via an Inline Stage shortcut.
2. Enable continuous multi-Room 2.5D/3D environments with retained live Stage occurrences, smooth camera handoff/blending/tracks, live dual-surface `Transition Material`s, unified 2D/3D configurable `Input Region` masks and highlights, and deterministic 2D/3D `Drop Surface`s.

**Planned Scope (`#728`–`#736`):**
- **Stage Continuity, Normalized Mount Identity, Reconciliation, Layered `resolve` & `Scene Stage` Isolation (`#728`):**
  - Stage-declared `continuity: room-local | continuous` (default `room-local`; inline Stages always `room-local`), per-mount `camera: <node> | inherit` (falling back to the Stage's primary authored Camera on first entry or restore without a saved pose), and normalized `ContinuousStagePresentationOwner { StageId }` paired with a fixed canonical slot (1:1 with `StageId` in v1, independent of list order and Room-local mount aliases, rejecting duplicate mounts per Room, persisted in V1 `save-file` `stageNodes` and cleared cleanly on unmount).
  - Atomic `FlowExecutor` candidate admission and stack reconciliation for **all** navigation modes including `Cut` (rolling back pre-commit hook writes cleanly on asset-admission failure, retaining compatible continuous mounts and reordering without remounting, resetting `room-local` mounts on every entry, retaining `continuous` mounts on same-Room re-entry unless `resetContinuous: true`), pure Stage-level Lua `resolve` hooks running on fresh drafts ahead of Room resolution, and strict `Scene Stage` isolation (`staged-room` always mounts under `ScenePresentationOwner`).
- **Additive 2D/3D `Input Region`s, Configurable Masks & `HotspotOverlay` Highlights (`#729`, `#733`):**
  - Add unified `Input Region` shapes and mask/highlight machinery across `2D Canvas` and `3D World` (analytic rects/polygons with Animation tracks, `visual-alpha`, per-region masks, indexed multi-region `Nearest`-sampled masks with background `0`, and `World3D` primitive `Box`/`Plane` meshes, `InputBox` volumes, and UV-mapped 2D masks on textured 3D planes—leaving `.glb` sub-meshes to the 3D Track) while keeping existing canonical V1 Room/Interactable boundaries intact until `#735`'s atomic cutover.
  - Decouple logical-pixel CPU coverage `hitTolerance` (exact hits always outranking tolerance-only hits, pre-`Reactive Driver` neutral) from the exact un-dilated mask fed into configurable `HotspotOverlay` Materials, with `#733` upgrading the shared `Hotspot Focus` workspace to persist polygons/masks/`hitTolerance`/`HotspotOverlay` on standalone Stage Visuals immediately (keeping legacy Room background & Interactable Focus shapes unchanged until `#735` cuts over inline Room Stage Visuals and unified Interactable Presentations atomically).
- **Unified 2D/3D `Drop Surface`s (`#730`):**
  - `Stage Node` `Drop Surface` attachment covering `Canvas2D` drop regions with optional 2D depth/scale luminance masks and `World3D` masked surface planes or Drop Slot pools, claimed as an ordered list by Rooms and committed via the existing atomic world move into `SessionState`'s upgraded `DynamicRoomOccurrence` in **Stage-root coordinate space** keyed by `#728`'s normalized `StageMountKey` (preserving Inventory/Location/placement/RNG on failed drop and restoring committed Stage-root transforms without mask resampling on admitted save restore; seam-ready for future Inventory drag-and-drop).
- **Stage-Wide Visual Presence, Three-State `Reachability` & `Location` Split (`#731`):**
  - Keep Stages Room-agnostic while projecting visible Interactable Instances across all Rooms bound to a continuous mount key; enforce Current Room three-state `Reachability` (`full`, `distant` [Verb-filtered or `approachExit` through Current Room Exit guards], `visual-only`) both at `Verb Offer` discovery and at final Exploration command admission across all bound Verb slots; model shared stateful scenery as Interactable Instances; keep Interactables strictly single-`Location` while decoupling conditional Character cast appearances from optional tracked `Location`; expose atomic Room+slot relocation bound to the same authoritative revision as a deterministic canonical-camera frustum visibility query.
- **Live Dual-Surface `Transition Material`s & Retained-Stage Camera Transitions (`#732`):**
  - Add `ShaderRole::Transition` (renderer-owned premultiplied `s_source` stage 0 and `s_target` stage 1, `u_progress`, author textures, premultiplied-alpha replacement output, plus built-in presets) while keeping `Fade` single-surface (`native_scene_target_count = 1`) and scoping dual live-surface revision retention to `Dissolve` and `Transition Material`. Add retained-Stage `CameraBlend` (quaternion SLERP + position/zoom/FOV without double-rendering retained Stages) and `CameraTrack` (pure authored `Motion Track` camera paths taking precedence over ambient camera tracks and settling to destination Camera on completion or `Skip`) under one `RoomNavigationTransitionOperation` `CausalBarrier`.
- **Additive Preparation → Single Atomic Cutover & Certification (`#734`–`#736`):**
  - `#734` (*Additive Preparation*): internal inline-Stage lowering engine, `StageEditor` `continuity` / reverse-usage / exposed `Input Region` declarations / `Drop Surface` UI, and CLI focused-render groundwork—preserving the current canonical V1 Room format until `#735`.
  - `#735` (*Single Atomic Cutover*): public Room inline-Stage + unified Hotspot + Room `compose` → `resolve` schema cutover across native C++, TypeScript, compiled-project, preview protocol, `contracts.tsv`, and migrated `feature-lab` (zero dual-schema window; fail-closed legacy-only and mixed-shape rejection tests), inline-origin `Hotspot Focus` integration, `RoomEditor` native `ViewportEditOverlay` inline editing, classified structural multi-owner **"Extract to Standalone Stage"** (`STRUCTURAL_AUTO_COMMIT_RULES`), and atomic retirement of legacy parallel Room spatial fields and `#684`'s deferred legacy parity backlog.
  - `#736` (*Certification Gate*): permanent **Reference Fixture E**, exact platform/build/command matrix, 6-axis invariance table, current-schema candidate workload preparation for matched-host `#653` 2D performance parity, `feature-lab` behavioral coverage map, certification ledger (`docs/architecture/certifications/room-stage-certification.md`), policy & CLI link-closure verification, and ADR `0008` acceptance.

---

### Phase 4 — Mount-Owned `Stage Controller`s, Modal `Stage Activity` Contracts, Session-Mounted Stages & Spatial Clickability Verification (`Cruel/nt#748`)

**Status:** Accepted (`#748`, `#749`–`#756`) under the maintainer-approved [reduced certification scope](../../architecture/certifications/spatial-phase4-certification.md) on `refactor/spatial-presentation` at implementation revision `8e3519b0c`. ADR `0010` is accepted (`#757` closed as unnecessary); Phase 5 implementation may proceed.

**Primary Goals:**
1. Promote the Phase 1 `#660` internal Lua ergonomics probe into a general-purpose, mount-owned **`Stage Controller`** attachment powering persistent cross-Room 2D/3D gameplay features (such as an interactive `World3D` corner compass), reusable `Composition` widgets, and modal interactive sequences—retiring `tests/script/stage_lua_probe.hpp`.
2. Add Session-wide and dynamic **`DesiredMountedStage`** overlays (`project.yaml` `sessionStages`, Scene `mount-stage`/`unmount-stage`, Lua `noveltea.stages.mount`/`unmount`/`mounted`) with clean overlay miss pass-through and canonical V1 `save-file` persistence.
3. Make modal **`Stage Activity`** (`run-stage-activity`) first-class in Scene `Flow` with a settled pre-entry outer transaction checkpoint, activity-wide read-only authority + runtime background-controller rejection gate, and zero Lua VM serialization—guaranteeing exact branch, state, and checkpoint parity across live play, different-cadence Replay, Rollback, and headless `stage-activity-outcome` mocks.
4. Close static-2D testing blind spots with controller-neutral three-state CPU spatial clickability verification (`verified`, `proven-unreachable`, `inconclusive` accounting for effective picker coverage including `Canvas2D` `hit_tolerance_px` and exact-hit priority) reporting caveats strictly as test-run-only warnings in the Tests tab and `noveltea test run`.

**Planned Scope (`#749`–`#756`):**
- **Controller Contract, Evaluation Precedence & Hybrid Static Closure (`#749`):** `StageControllerAttachment` on `Stage Node` (`Stage` or `Composition`, max 1 per node; `clock`, `fixedStepMs` `[8, 250]`, `maxTransientNodes` default `512` / aggregate cap `2048`, `escapeBehavior`, optional `activityContract` restricted to `Stage` nodes with max 1 per `Stage`, explicit `dependencies` across all 7 resource kinds); `Controller` evaluation strictly ahead of `Reactive Driver` (tested with synthetic samples); closed token-wise Lua literal resource inference traversing `import("<moduleId>")` closures + primitive-only `spatial-3d` derivation + distinct per-controller mount allowlists in `FeatureContractGraph`.
- **Session-Wide & Dynamic Stage Mounting (`#750`):** `DesiredMountedStage` keyed by `{ PresentationOwner, StageMountSlotId }`, canonical required V1 `save-file` `presentation.desiredMountedStages` array (preserving equal-order mount sequence across Save/Load; unchanged projects preserve bit-identical `sc2:` hashes in both C++ and TypeScript projections), bottom-to-top compositing below RmlUi Screen UI, scoped overlay miss pass-through in `StagePresentationBackend::pick`, and `authoring-lua-source-registry.ts` `stages` fallback dependency registration.
- **Headless Three-State CPU Spatial Clickability & Test-Run Warnings (`#751`):** Backend-neutral canonical-resolution evaluator sharing `#750`'s overlay stack arbitration, bounded multi-point/sliver/tolerance-edge candidate search + exhaustive effective-coverage proofs for `proven-unreachable`, `spatial-clickable` (with `allowInconclusive`, default `false`), pre-action `verifyClickable`, `noveltea test run --verify-spatial`, and test-run-only warnings never polluting `noveltea validate`.
- **Presentation-Side Controller Lua Runtime, Split Authority & Input (`#752`):** Dedicated presentation-side `ScriptRuntime` instantiating both entry chunks and `import(...)` helper modules fresh per occurrence under instruction budgets; `StageControllerAmbient` two-phase atomic `ControllerCommandBatchInput` commits (upfront revalidation, trailing navigation rollback, fault discard, accepted-only Replay journaling) vs. read-only `StageControllerActivity`; subtree-scoped stale-checked handles + writable-only `commit_transform()` + child-wins overlapping descendant writes; `dt <= 50 ms` / `maxFixedSubsteps = 8` excess-dropping scheduler; closed platform-neutral keyboard/gamepad vocabulary + focus/pause/Escape routing in `HostInputRouter`; fail-closed fault quarantine.
- **Bounded Synchronous Transient Spawning & Disposable SFX (`#753`):** `spawn_node`, `spawn_sprite`, `spawn_mesh` (`box`/`plane`), `spawn_text`, `spawn_input_region`, `spawn_composition` (disallowing nested `Controller`s; full expanded-subtree accounting against per-controller and aggregate caps; atomic `nil, err` rejection preserving prior frame/leases), per-controller static allowlist enforcement, bounded disposable `ctx:play_sfx` voices, unmount-only cleanup, and retirement of `tests/script/stage_lua_probe.hpp`.
- **Modal `Stage Activity` & Headless Mock-Outcome Tests (`#754`):** Viewport-mounted `run-stage-activity` targeting a single-`activityContract` `Stage`, `SceneActivityPreEntryPosition` pre-entry outer transaction checkpoint, illegal persisted `StageActivityFlowBlocker` rejection, activity-wide read-only subtree + runtime rejection of all background controller batches during the barrier, callback-buffered terminal settlement (`finish`, `onCancel` gated by `allowCancel`, `onFault`, admission failure, owner exit, non-skippable Semantic Skip), and `stage-activity-outcome` + `expectInputs` headless playback.
- **Preview Modes, DevTools & Editor Workbench (`#755`):** Explicit **Neutral** (Edit/scrub/`noveltea render` default), **Live Play**, and **Live Paused** controller preview modes over V1 preview IPC with read-only preview queries and local signal/outcome traces; `DevtoolsStageSnapshot` observability; `CommandBus`-backed Editor UI across `StageEditor`/`CompositionEditor`, `SceneEditor`, Project settings (`sessionStages`), and Tests tab (distinct test-run warning presentation).
- **Certification Gate (`#756`):** Permanent **Reference Fixture F** (`tests/projects/spatial-reference-f` covering 3D corner compass, modal 3D/2D `Stage Activity` live/Replay/Rollback/mock parity, and three-state clickability + fault quarantine), all six invariance axes, `scripts/spatial-2d-baseline.py --check-phase4-gates` (`spatial_passes <= 4`, zero depth/rebuild/idle-controller counters, `+5%` p50 / `+10%` p95 matched-host tolerances), `feature-lab` 100% pass, policy/CLI link-closure gates, `docs/architecture/certifications/spatial-phase4-certification.md`, and ADR `0010` acceptance.

**Cleanly Deferred Out of Phase 4:**
- Planar walkable-region / 2D-XZ collision slide helpers (deferred cleanly to the 3D Track / later free-roam slice).
- Diegetic in-world `Render Surface` interactive `Stage Activity` input forwarding and bare `Composition` activity launches without a host `Stage`.
- Project-wide user-remappable `InputAction` bindings UI (Phase 5).

---

### Parallel 3D & Rich-Media Track (Specs 3DA–3DD)

**Primary Goals:**
Expand NovelTea's hybrid 2.5D/3D and animated-character expressiveness cleanly through Phase 1's `RenderHost`, `FeatureContractGraph`, and `compiledFeatures` seams — without ever bloating core presentation or 2D-only projects.

**Scheduling:** Phase 1 and cleanup `#665`–`#666` are closed; Phase 4 is accepted. Grilling, specification and independently green implementation of the 3D model track may begin now, concurrently with Phase 5A–5C. Neither track is a blanket prerequisite of the other. Phase 5C's Fixture G remains a commercial VN-loop fixture, not a 3D-track certification gate. Coordinate changes to shared authoring schemas, compiled-project wire, Feature Contracts, asset residency, preview protocols, Save Contracts and Feature Lab; rebase or serialize overlapping atomic cutovers rather than maintain parallel schema versions.

**Grilling order and delivery boundaries:** Grill **3DA only now**. Consider 3DB–3DD requirements as forward design constraints, not detailed implementation commitments or tickets. Each spec has a separate parent issue, implementation ticket set and V2 certification owner. Begin 3DB and 3DC grilling once their relevant 3DA contracts are stable and exercised in a substantial implementation (not necessarily after 3DA's final V2 gate). Their implementation can overlap on independently green integrated foundations; identify any remaining upstream acceptance dependencies in their tickets. Begin 3DD grilling when relevant 3DB/3DC material, skinning and expression contracts are similarly proven. Do not require full lighting to implement general skeletal animation. No 3D spec is a blanket prerequisite for Phase 5 or vice versa.

#### Spec 3DA — Model Foundation (`Cruel/nt#777`, `#778`–`#786`)

**Status:** Specified, EGM-reviewed & ticketed (`Cruel/nt#777`, `#778`–`#786`, `ready-for-agent`; Wave 1 `#778` ready now, V2 certification owner `#786`). See [MODEL_FOUNDATION_SPEC.md](MODEL_FOUNDATION_SPEC.md), [proposed ADR 0013](../../adr/0013-prepared-models-and-animation-evaluators.md), and [MODEL_FORMAT_RESEARCH.md](MODEL_FORMAT_RESEARCH.md).

- Static glTF 2.0 Model Assets (`.glb` preferred, `.gltf` with resolved dependencies): native import, validation, packaging, typed asset identity, model-local hierarchies, triangle geometry, bounds, UVs/normals/colors, textures, multiple primitives/materials and an unlit baseline.
- GPU vertex/index/material preparation through `RenderHost`; `AssetManager`, `FeatureContractGraph`, `compiledFeatures`, `MandatoryAssetGate` and `AssetLease<T>` integration. Share persistent geometry between occurrences; preserve 2D-only feature gating.
- Model-local node transforms and rigid animation: named targets, independently movable parts, transform overrides, glTF TRS clips, playback/seek/loop policy, Motion Track and Stage Controller interaction, explicit gameplay Input Regions. Model-local nodes are not implicitly Stage Nodes; grill addressing and ownership.
- Native CLI inspection, validation and render feedback; editor placement, bounds and selection. See [Model format research](MODEL_FORMAT_RESEARCH.md) for open-format/AI-authoring rationale and candidate tooling. External procedural scripts and generative 3D exporters are authoring workflows, not player dependencies.
- Forward constraints: material and vertex contracts suitable for future lighting, skinning and morphs; stable target identity and clip/time ownership suitable for later animation. Avoid speculative runtime implementations of those later features.

**Accepted foundational decisions (3DA grilling, round 1):**
- Separate `Model` attachment and typed Model Asset; retain primitive `Mesh`. Model Nodes remain model-local, independently addressable within a Model Occurrence, not implicit Stage Nodes.
- Prefer self-contained GLB as the source interchange format. Editable Projects may also use glTF with bounded local dependencies resolved by native compilation/packaging. Round 2 refines the package representation below. No new public proprietary mesh format. External authoring sources use existing Asset attachments.
- Accept conventional glTF materials with a diagnosed unlit fallback; base color, texture, vertex colors, alpha modes, double-sidedness, UVs and sampling are in scope. Preserve relevant source data for subsequent lighting support.
- Compiler-derived `model-3d` implies `spatial-3d`; primitive-only 3D and ordinary 2D players need not include model processing. Native graphics-free authoring inspection/validation is available regardless of player feature closure.
- Evaluate cgltf as the bounded parser under dependency policy. Keep gameplay Input Regions explicit; imported geometry does not automatically become gameplay picking or collision.
- Reject unsupported structural/deformation capabilities; material fallback is explicitly diagnosed. Rigid TRS is in scope; supported feature matrix will be finalized after considering animation backend capabilities.
- See [animation backend research](MODEL_FORMAT_RESEARCH.md#animation-evaluation-ozz-animation) for the Ozz evaluation behind the round 2 decision. Dependency admission remains a delivery requirement.

**Accepted decisions (3DA grilling, round 2 Q4–Q8):**
- Model Assets may declare stable Model Bindings for Model Nodes and Model Clips. Allow direct unambiguous source names. Inspection exposes the hierarchy and supports repairing ambiguous or stale targets. Never silently retarget a reference after re-export.
- A Stage Node carries at most one Model, exclusive with other primary drawable attachments. Use child Stage Nodes for independent Models. Input Regions and Stage Controllers remain compatible.
- Concurrent Model Clips on one Model Occurrence may independently write disjoint channels (Model Node plus translation, rotation or scale). Support deterministic replacement and diagnose ambiguous writers. Weighted blending, crossfades and animation layers stay outside 3DA.
- An explicit Input Region may follow a Model Node on the same Model Occurrence using its evaluated logical pose. Preserve Stage hit identity and Replay guarantees. Stage Controllers can query Model Node transforms within their authority. General Stage Node parenting to Model Nodes is deferred.
- Native Model Asset inspection and preview cover hierarchy, clips, materials, diagnostics and binding repair. Support Stage and Composition placement, selection, bounds, framing, gizmos, local Model Node overrides, clip audition and deterministic timeline scrubbing. Provide machine-readable CLI inspection and focused rendering. Geometry, imported hierarchy and source key editing stay in external tools.

**Accepted decisions (3DA grilling, round 2 Q2 export direction and Q3a–Q3c):**
- Native export prepares models and may produce private optimized geometry and animation artifacts. Route embedded and referenced images through the shared texture preparation path so future export compression applies equally to both. Separate prepared texture resources from the model payload. The full texture compression feature is independently deliverable.
- A Model attachment selects a glTF scene and optionally a subtree within it. Offer scene selection in applicable selectors for multi-scene Assets. Ordinary placement defaults to the whole scene. Occurrences share the underlying prepared resources while keeping independent poses.
- Provide an explicit one-time native import into an editable 3D World Stage through CLI and Editor. Preserve representable transforms, named objects, camera poses and projections, and shared references to the Model Asset. Source re-export does not regenerate edited Stage records automatically.
- Stage import defaults to **Top-level objects** (one independently editable Stage Node per scene root). **Whole scene** keeps one Model with optional camera extraction. **Selected objects** lets authors choose groups or objects to expose. Apply each transform once. Keep animated groups together and diagnose splits that would break clip ownership.

**Accepted decisions (3DA grilling, round 2 Q1a–Q2b):**
- NovelTea owns playback timing, occurrence lifetime, replacement and persistence semantics. Keep sampling and pose capabilities specific to each presentation backend. Implement only the 3D Model consumer here.
- Ozz is the sole planned 3DA evaluator, subject to dependency admission. Keep it optional at build time and allow other evaluators later. Derive requirements from prepared content and validate them against the actual player template. Static models need no evaluator. Never silently substitute evaluators. No parallel production glTF sampler in 3DA.
- Native host tools own glTF parsing and offline conversion. Editor WASM and players consume the same private, single-current-version Prepared Model format with validated geometry, hierarchy, bindings, material and texture references, and evaluator-specific clip data. Keep cgltf and offline conversion libraries out of those consumers.
- Cache texture preparation separately from geometry and animation. Focused preview and Play can reuse compatible prepared resources across edits. Preserve their independent staging and publication lifetimes. Keep interactive editing responsive while enabling compressed cache hits when available.

**Accepted decisions (3DA grilling, round 3 Q2–Q7):**
- Host preparation normalizes triangle primitives (`TRIANGLES`/`TRIANGLE_STRIP`/`TRIANGLE_FAN`) and sparse accessors; preserves `POSITION`, `NORMAL` (for 3DB), `TEXCOORD_0`, and `COLOR_0`; supports `baseColorFactor`, `baseColorTexture` (`KHR_texture_transform`), `KHR_materials_unlit`, `alphaMode` (`OPAQUE`/`MASK`/`BLEND`), `doubleSided`, and sampler modes; diagnoses non-unlit PBR fields as unlit fallback; and rejects `LINES`/`POINTS`, Draco/meshopt compression, skins, morph targets, and unknown `extensionsRequired`. Keep Prepared Model fields strictly scoped to what 3DA consumes (atomic cutover in 3DB/3DC).
- Model Node local TRS composition mirrors Stage transform order per channel: imported rest pose → active Model Clip channel (masked) → authored/desired Model Node override → Motion Track (replace then additive) → Stage Controller local override → Model hierarchy parent composition → owning Stage Node world matrix. Motion Tracks may target bound/named Model Node TRS channels; Stage Controllers may read Model Node transforms and drive disposable overrides/clip playback within their authority.
- Support declarative initial clip entries on `Model` attachments plus Scene/Dialogue/Lua playback commands (`play`/`pause`/`seek`/`replace`/`stop`) honoring disjoint-channel arbitration. Persist active authoritative clip state as Desired Presentation State in Save File V1 for exact Load/Rollback/Replay parity (including following `Input Region`s); advance on the Stage's `gameplay` clock by default (opt-in `ambient` clock); snap finite `once` clips to terminal pose on Semantic Skip without stalling on loops.
- Keep Model materials asset-defined in 3DA; defer per-occurrence material/shader overrides to 3DB.
- Precompute per-node local AABBs on the host and compose dynamic world AABBs from evaluated Model Node poses; submit `OPAQUE`/`MASK` before far-to-near sorted `BLEND` primitives (depth-test on, depth-write off); use editor-only mesh/node raycasting in `ViewportEditOverlay` while keeping gameplay picking exclusively on explicit `Input Region`s.
- glTF-to-Stage import converts infinite perspective `zfar` to a finite default with a warning and diagnoses orthographic aspect mismatches; keeps non-decomposable/sheared matrices inside a Model subtree rather than silently distorting promoted Stage Nodes; and preserves multi-root/camera-ancestor clip ownership by grouping coupled roots in `Top-level objects` mode (with diagnostic) and rejecting clip-splitting selections in `Selected objects` mode unless omitting the clip is accepted.

**Accepted decisions (3DA grilling, round 4 & final confirmation):**
- Reuse the existing `TextureAsset` loader in 3DA behind the separated texture-dependency seam (preserving color-space, alpha, and sampler metadata per texture, with zero duplicate RGBA8 code); defer per-image compression settings (`lossless` vs. compressed), `texturec` preview caching, and direct KTX upload to the dedicated shared Texture Compression spec.
- Keep `model` Assets themselves non-localized in 3DA. Keep embedded `.glb` textures inside the `.glb` by default on import, while letting any named material/texture slot bind an ordinary `image` Asset `$ref` or extract on demand (Inspector action / `noveltea asset import --extract-textures`) so model textures participate in existing `image` Asset localization, sharing, reverse-usage tracking, and future per-image compression.
- Support per-occurrence `textureOverrides` (`slot -> image Asset $ref`) on `Model` attachments (reusing the same named texture slots and `image` Asset localization/residency), while keeping full shader/material overrides deferred to 3DB.
- Support `Stage Controller` `ctx:spawn_model` under the existing static literal/explicit-dependency allowlist, `maxTransientNodes` budget, and `FeatureContractGraph` feature derivation.
- Derive two `compiledFeatures` flags: `model-3d` (implies `spatial-3d`) and `model-3d-ozz` (implies `model-3d`, emitted only when reachable prepared models contain Ozz clip data); never use roadmap spec identifiers such as `3da` in engine, schema, CLI, test, or fixture names.
- Certify V2 with a dedicated permanent `model-reference` fixture (separate from Phase 5C's VN Fixture G) covering static multi-material props, localized/per-occurrence `textureOverrides`, articulated concurrent Ozz animation with bindings and following `Input Region`s across live/Replay/Save/Rollback/Skip, glTF-to-Stage import, feature-gating/dependency admission, and Linux/Editor WebGL2/Android parity.

All 3DA decisions are consolidated in [MODEL_FOUNDATION_SPEC.md](MODEL_FOUNDATION_SPEC.md).

#### Spec 3DB — Lighting & Materials

**Grill after:** 3DA's geometry and material contracts are substantially implemented.

- `Light` attachment on `Stage Node` (ambient/hemisphere, directional, point, spot) inheriting node transforms.
- Normal-aware rendering, stylized VN-appropriate cel/toon and rim lighting, simple Lambert/Blinn-Phong or bounded glTF metallic-roughness shading; decide PBR subset, normal maps and emissive support.
- Optional shadow-map `Render Surface` passes through `RenderHost`'s acyclic pass DAG; light/frustum editor gizmos.

#### Spec 3DC — Animated Models

**Grill after:** 3DA's model hierarchy, target addressing and clip/time contracts are substantially implemented. May proceed in parallel with 3DB.

- glTF skins, joints, inverse bind matrices, vertex weights, named clips, deterministic sampling, playback and basic animation blending.
- Morph targets, animated morph weights, facial expression bindings and mouth-shape controls; define composition with skinning.
- Integrate `model-3d` realization under existing semantic `CharacterPresentationProfile`s. Automatic speech-driven expressions should use Phase 5B's unified Speech Signal once available, not introduce a competing system; basic morph support is independent of Phase 5.

#### Spec 3DD — Humanoid Characters

**Grill after:** Relevant 3DB and 3DC contracts are substantially implemented.

- VRM 1.0 humanoid mappings, standardized expressions, gaze, avatar metadata, MToon shading and VRMA retargeted animation using the common glTF pipeline, not a separate renderer.
- VRM spring bones, bounded IK, advanced animation blending/layering and higher-level motion controls; define deterministic versus disposable simulation, replay, rollback and scrub behavior.
- Specify supported extension subsets and admission diagnostics; do not claim full VRM conformance for partial implementation. Pull basic crossfades into earlier specs where their acceptance requires them.

**Other Rich-Media Work (separate specs when prioritized):**
- **Spine and Live2D Character Presentation Backends:** Optional engine-layer Feature Modules underneath the existing semantic `Character` model, separate from the four glTF/model specs.
- **Particle Feature Module (bgfx):**
  - Declarative particle emitter attachment on `Stage Node` (2D and 3D rain, snow, petals, dust motes, embers) using transient GPU buffers and strictly `Disposable` simulation state (resetting cleanly on Load/Rollback, snapping neutrally on scrub).
- **3D Positional `AudioSource` Attachment & Spatial Audio Binding:**
  - `AudioSource` attachment on `Stage Node` (deriving 3D world position from the owning node's transform, using the active `Camera` node as the default `miniaudio` right-handed Y-up listener with optional explicit listener override, and degrading cleanly to stereo pan on `2D Canvas` Stages), plus generalizing `AudioPanSource` on one-shot/Voice audio operations into an optional snapshot-or-tracking spatial source binding.
- **Additive `Stage Node` Visual Primitives:**
  - Per-node `BlendMode` (`Normal`, `Add`, `Multiply`, `Screen`), subtree clipping (`clip_children`) and declarative `AlphaMask`, built-in `ColorMatrix` color-grading and `flatten` subtree `blur`, and optional live proxy/mirror projections via `Render Surface`s.
- **3D Authoring & Editor Ergonomics:**
  - Optional 3D group `flatten` (if real authoring demand emerges), 3D camera framing shortcuts, light/frustum debug gizmos in `ViewportEditOverlay`, and `.glb` drag-and-drop asset placement.

**Phase 1 Seams to Read Before Grilling:**
- `RenderHost` (`create_color_depth_surface`, `RenderPassContext::submit_static` / `submit_transient` / `set_camera`, `RenderSurfacePool`) and the Feature Module seams tracked in `#665`–`#666`.
- `FeatureContractGraph`, `core::Mesh` (`material` reserved for `engine-3d` shading), `core::LayoutSurface` (authored logical surface extent vs. current `full_viewport` allocation), and `compiledFeatures` template/package admission (`#654`, `#657`, `#658`).
- `apps/editor_preview/viewport_edit_overlay.{hpp,cpp}` and `viewport_edit_bridge.cpp` (`#661`).

**Pre-Grilling Decision Frontier for the 3D Track:**
1. **Spec boundaries and parallelism:** Start with 3DA only, then 3DB and 3DC when their relevant 3DA contracts are proven, then 3DD. Decide separately where independent particles, positional audio, Spine/Live2D and free-roam helpers enter the schedule; coordinate positional audio with Phase 5B's audio contracts when applicable. The Feature Module cleanup `#665`–`#666` is closed.
2. **Shading model & `Mesh::material`:** Unlit + stylized cel/rim lighting vs. a bounded glTF metallic-roughness PBR subset (activating `core::Mesh::material` / `engine-3d` Material role and managing shader variant/compile-time budget across Linux, Web/GLES, and Android).
3. **Feature gating granularity:** Keep everything under `spatial-3d` or split heavier optional runtimes (`spine`, `live2d`, `model-3d-skeletal`) into separate `compiledFeatures` flags so player templates stay lean?
4. **Asset size, diegetic surfaces & mobile/Web budgets:** Texture/mesh compression, glTF subset validation (rejected extensions), authored logical dimensions for diegetic `LayoutSurface`s, and memory-residency budgets on Web and Android.

---

### Phase 5 — Commercial VN Player Loop, Audio DSP & Authoring Ergonomics (Specs 5A, 5B & 5C)

**Primary Goals:**
Complete the end-to-end commercial visual-novel player experience and smooth out high-frequency authoring ergonomics once the core spatial, motion, text, and controller layers are proven in real projects. Phase 5 is divided into **three focused specs** so each stays sharp and verifiable: **5A** and **5B** can be grilled back-to-back and implemented in parallel once `#756` closes, while **5C** is grilled after 5A and 5B lock down the final Dialogue/Scene field set.

Built-in system Layouts (`engine/assets/system/ui/`) remain clean functional fallback defaults exposing the new `noveltea` RmlUi data-model bindings and typed commands; full visual shell redesign remains tracked separately in `docs/ui/BUILT_IN_LAYOUT_AUDIT.md`.

#### Phase 5A — Core VN Player Loop, `Player Profile`, Settings, Keybinds & `Dialogue Window` (`Cruel/nt#758`, `#759`–`#767`)

**Status:** Accepted 2026-12-11 (`#758`, `#759`–`#767`) at implementation revision `68903b2b9`. [V2 certification](../../architecture/certifications/spatial-phase5a-certification.md) passes all six witnesses, full native and Editor regressions, cold Feature Lab, Web/WASM reload persistence and matched 2D/history gates. ADR [`0011-player-profile-rollback-and-vn-player-loop.md`](../../adr/0011-player-profile-rollback-and-vn-player-loop.md) is accepted. Joint DSP × Rollback verification remains owned by Phase 5B/5C; V3 release qualification is separate.

**Settled Scope:**
- **Multi-Profile Isolation (`Player Profile`) & Transaction-Bound `PlayerProfileState` (`#759`):** Per-project `<root>/profiles/<profileId>/{settings.json, profile.json, saves/}` indexed by `profiles.json` (both `profiles.json` and `profile.json` inventoried as V1 boundaries in `contracts.tsv`; auto-created default profile; optional copy-settings on create; atomic `ProfileGeneration` switch invalidating pending autosaves/thumbnails; intact-directory registry recovery). `profile.json` holds the monotonic authored-ID seen-content ledger (credited on final-page completion / choice selection, with `seenTracking: never` / scoped `seenKey`) plus Project-declared typed **Unlocks** and non-rewinding **Profile Properties**, buffered on runtime transactions and isolated in Replay.
- **Atomic `RuntimeUserSettings` V1 Expansion & Purpose-Aware `voiceLocale` (`#761`):** Single strict V1 cutover covering UI/text scales, 5 audio bus volumes, bounded playback preferences (`textRevealSpeed` `0.25–4.0` + `instant`, `autoAdvanceDelayMs` `0–10000` ms default `1500`), `touchGesturesEnabled`, active `textLocale`, independent **`voiceLocale`** (strictly `AudioPurpose::Voice` via `{AssetId, AudioPurpose}` lookup distinguishing `ExplicitSource` vs. absent variant, optional voice-only `audioLocales`), and canonical typed `inputBindings` override map (rejecting obsolete 2-field files under `SCHEMA_VERSION_POLICY.md` while reconciling newly added/retired declaration IDs on valid V1 documents).
- **Dedicated `SystemLayoutRole::Dialogue`, Per-Dialogue Layout Overrides & Retained `Dialogue Window` (`#760`):** Promote `SystemLayoutRole::Dialogue` (`dialogue.rml` fallback for ADV and NVL modes, unifying `<nt-active-text>` + Continue selection and migrating `feature-lab` atomically), allow per-Dialogue `layout: <LayoutId>` overrides (`preserve | conceal`), and retain engine-owned `Dialogue Window` entries in Save File Format V1 (`presentationMode`, `windowPolicy: replace | append`, `clearWindow`, `includeChoicesInWindow`, `maxWindowEntries`, shallow-merged static `PersistableValue` `meta` + optional `dialogueLineMetaShape`, `previous_line` crossfade hook, localized `CapturedMessageOccurrence` re-realization vs. frozen `LuaTextExpression`).
- **Remappable `Input Action`s & Non-Colliding Android/Mobile Input (`#762`):** Single host input arbitration order, two-tier `Input Action`s over `StageControllerKey` (`ctx.input:is_action_down` / `on_action` with static literal + runtime dynamic validation), dual keyboard/gamepad + mouse-wheel slots, `F10`/soft-lock guards, Android Back per-context rules, and Dialogue/Scene-scoped touch gestures (`swipe up` for `hide_ui`, preserving Android DevTools' existing 2-finger hold unchanged).
- **In-Memory `Rollback` / `Rollforward`, `blockRollback`, `Quicksave` & `TextLog` Jump (`#763`):** Bounded in-memory ring buffer of structured Save File Format V1 payloads captured at player-facing wait boundaries + `SceneActivityPreEntryPosition`, bounded by both `maxSteps` and a combined byte budget (default `32 MiB`), shared graphics-free candidate restore seam, per-visit `TextLogEntry` `occurrenceId` jumps, `blockRollback` barriers, and `TypedSaveSlotId::Kind::Quicksave` (available even when Rollback is disabled).
- **VN Playback Controls (`#764`), Headless CLI Tests (`#765`), Electron Editor & Preview (`#766`) & V2 Certification (`#767`):** Pure-presentation `Hide UI`, stale-event-safe voice-synced `Auto-Advance`, `Hold & Toggle Skip` (`skipAfterChoices` resumes after manual choice; `[pause lock]` unseen-honor vs. seen-bypass), compact tappable VN strip (`Back`, `Fwd`, `Log`, `Auto`, `Skip`, `Hide`, `Q.Save`, `Q.Load`) + Scene Text fallback touch controls + live `window_entries[].seen` lookup, headless `noveltea test run` Phase 5A steps with automatic Rollback capture disable when unused, `CommandBus` Editor workbench + ephemeral Preview Profile & Rollback inspect/toggle IPC, and V2 witness certification (`#767`) with ADR `0011` acceptance.

#### Phase 5B — Audio DSP Filters, Smooth Ducking, Intro/Loop Markers, Seeking & Unified Speech Reactivity (`Cruel/nt#768`, `#769`–`#776`)

**Status:** Accepted 2026-12-11 (`#768`, `#769`–`#776`) at implementation revision `71cbab7f7` on `master`. The [V2 certification ledger](../../architecture/certifications/spatial-phase5b-certification.md) records the joint Phase 5A × 5B invariance witness, relevant native/CLI/Editor regressions, cold Feature Lab, Web/WASM builds and audio smoke, matched 2D parity, idle DSP and policy gates. ADR [`0012-audio-dsp-looping-and-speech-reactivity.md`](../../adr/0012-audio-dsp-looping-and-speech-reactivity.md) is accepted. V3 hardware audio soak and release qualification remain separate.

**Settled Scope:**
- **Owner-Scoped `Audio Filter` DSP (`miniaudio`), Parallel Wet-to-Wet Order Crossfade & Isolated `UiSound` Group (`#769`):** Fixed bounded `HPF → LPF → Reverb` chain in signal order `Instance DSP → Bus DSP → Smooth Ducking → Bus User Volume → Master` (zero-CPU inactive bypass; pre-initialized dual order-2/order-4 `ma_hpf_node`/`ma_lpf_node` performing parallel wet-to-wet ~`12 ms` crossfade on live order changes; self-contained zero-dep deterministic Freeverb `ma_node_base`; smooth `fadeMs` logarithmic cutoff / linear wet+reverb glides + `clear_filter` glide to lower owner/dry) targeting `Audio Purpose` buses (`music | ambience | voice | sound-effect`, isolating `ui-sound` onto its own `ma_sound_group`) or owner-qualified `DesiredAudioInstanceId`s (`{ instanceOwner, instanceId }`). Arbitrated by owner precedence (`Dialogue > Scene > CurrentRoom > NamedRoom > Session`), persisted in Save File Format V1 (`desiredAudioFilters: []`) with strictly `Disposable` delay lines and ramps, authored via Scene `audio-filter`, Dialogue `audio-filter`, and `noveltea.audio.set_filter` / `clear_filter` / `filter_state(target, kind_or_nil, options)` Lua APIs, and owning the reusable `noDevice` PCM render + deterministic job-pump test seam.
- **Unified Speaker-Attributed `Speech Signal` (`auto | voice | text`), `CharacterAutomaticSpeaking` & `speech-reactive` `Reactive Driver` (`#770`):** Strictly `Disposable` host-sampled signals combining lock-free atomic pre-volume/pre-filter `AudioPurpose::Voice` RMS (`speechSync: false` opt-out for grunt/bark cues) and live `ActiveTextPlaybackState` delivery cadence. Explicit EOF and pause precedence: active eligible Voice takes priority in `auto` even past `[wait]`/text completion; natural Voice EOF is an immediate hard stop on Character (when no fallback Voice/text applies) while `speech-reactive` decays via `releaseMs`; individual Voice pause excludes only that Voice; gameplay pause freezes `gameplay`-clock drivers (retaining state on resume) and leaves `Character` `always` tied strictly to `actor.speaking`; hard lifecycle stops reset both consumers immediately without breaking occurrence identity. Drives upgraded `CharacterAutomaticSpeaking` (`syncMode: auto | voice | text | always` with clean `blink` fallback) and `speech-reactive` `Reactive Driver` (`source`, `speaker`, `threshold`, `gain`, `attackMs`, `releaseMs`, `amplitude`) while keeping `noveltea_domain` audio-free.
- **Orthogonal Smooth Bus-Level Voice Ducking (`#771`):** Extends `VoiceDuckingSettings` with `attackMs`/`releaseMs`/`holdMs` (omitting defaults `80/350/100` from `sc2:` projection), realized as a smoothed bus multiplier on `Music`/`Ambience` strictly orthogonal to Phase 5A's `AudioSystem::set_bus_volume()` sliders and track fades, driven by a dedicated `0 → 1` / `1 → 0` actively-playing-unpaused `duck == true` aggregate count on unscaled audio-engine time (capturing in-flight gain on `1 → 0`, never restarting attack on overlapping Voices, ~`5 ms` internal de-click on zero durations, and per-cue `duck: false` opt-out).
- **Continuous Streamed Intro-to-Loop Markers (`audioLoop`), `startMs` & Generation-Tagged `Disposable` `audio.seek` (`#772`):** Asset-default millisecond `audioLoop: { startMs, endMs }` (decode-free static validation in `noveltea validate`; localized physical Asset inheritance with locale cursor clamping inside `[0, newEndFrame)`; post-admission off-callback primed in-place `loopRange` updates persisted as canonical nullable `loopRange` on `SavedDesiredAudio`), continuous streamed custom-loop data-source realization over seekable VFS (avoiding pinned `miniaudio` 0.11.25 `STREAM` `MA_BUSY` short reads at custom loop seams) quantized against actual output sample rate into half-open `[startFrame, endFrame)`, initial-only `startMs`, and generation-tagged `Disposable` Lua `audio.seek(...)` matching both live and `PendingPreparation` operations (superseding `startMs`), distinguishing valid EOF `CompleteAudioInput` completion from backend-failure invocation cancellation for awaited `play_and_wait` `CausalBarrier`s.
- **Headless CLI Expectations (`#773`), Prospective PCM-Budgeted Electron Waveform Scrubber (`#774`), Editor Workbench (`#775`) & V2 Certification (`#776`):** Graphics-free/device-free `noveltea test run` semantic expectations (`expect-audio-filter`, `expect-desired-audio`), authorized main-process IPC zero-dep Web Audio `<canvas>` waveform scrubber enforcing a global `128 MiB` prospective decoded-PCM budget from trustworthy container metadata (refusing decode when duration/channels are unknown, holding reservations until `decodeAudioData` settles, bounded peak-only LRU cache, explicit `<= 128 MiB` `<audio>` vs. `> 128 MiB` unavailable fallback tiers, `"Test Loop"` seam preview), full `CommandBus` Editor workbench controls, and V2 gate `#776` certifying a minimal synthetic 6-axis joint fixture (pinning integrated Phase 5A `#763` Rollback × 5B DSP/loop reconstruction), an audio-enabled idle-DSP probe alongside matched `#653` 2D parity, extended `web-audio-smoke.mjs` (active filter, ducking, RMS), migrated `feature-lab` accounting, and ADR `0012` acceptance.

#### Phase 5C — Canonical Sparse Dialogue/Scene YAML Shorthands, Inline `[icon]` & Reference Fixture G

*(Grill after Phases 5A and 5B lock down the final Dialogue and Scene schemas so canonical sparse rules cover the complete field set and `feature-lab` migrates once.)*

**Planned Scope:**
- **Canonical Normalized Sparse YAML for Dialogues & Scenes:** Concise, diffable defaults shared identically by humans, AI agents, `noveltea format`, the CLI compiler, and the Electron Editor (e.g., bare-string inline text, omitting default `markup: plain` / `speaker: null` / zero-length `timeline`, and consistent inline `[nt-cue ...]` round-tripping with zero format-churn expansion).
- **Inline `[icon]` in `ActiveText` / BBCode v1:** Inline image/asset icon tokens laid out cleanly in `TextEngine` (both RmlUi `ActiveText` and Stage `Text`), wired through `FeatureContractGraph` for validation/packaging/readiness, and respecting line metrics and reveal progress.
- **Full Commercial VN Loop Certification (`Reference Fixture G`):** Permanent fixture exercising 5A + 5B + `[icon]` authored in the final sparse YAML, `feature-lab` & Agent Kit alignment, and matched `#653` 2D parity verification.

---

## Backlog / Potential Future Features (Deferred Out of Phase 5)

Explicitly filed for future consideration rather than bundled into Phases 5A–5C:

- **Inventory drag-and-drop onto Room-claimed `Drop Surface`s:** RmlUi/Host drag gesture, hover-valid preview, and drop dispatch over `#730`'s existing explicit UV/slot `move_interactable` Drop contract.
- **Screen-reader integration & image alt text:** Backend-neutral announcement stream, image alt text metadata, Web ARIA live region, and native OS accessibility bridges (AT-SPI, UIA, NSAccessibility, Android TalkBack).
- **Planar walkable-region / 2D-XZ collision slide helpers** (deferred from Phase 4 to the 3D Track / free-roam slice).
- **Diegetic in-world `Render Surface` interactive `Stage Activity` input forwarding** and bare `Composition` activity launches (deferred from Phase 4).
- **Built-in system Layout visual shell redesign** (tracked separately in `docs/ui/BUILT_IN_LAYOUT_AUDIT.md`).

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

At the end of every phase (starting with Phase 1 final certification `#664`):

1. **Audit against the phase's parent spec:** Verify all permanent reference fixtures, pixel/smoke assertions, policy checks (`module-boundary-policy`, `cxx-policy`, `noveltea-schema-version-policy`, CLI link-closure), and 2D performance parity. Following the CLI rendering cutover, certify graphics-free ordinary CLI startup and operation with graphics libraries absent, optional render capability and applicable focused render parity in addition to preserving the existing CLI link-closure gate.
2. **Update this roadmap:** Mark the completed phase done, record any concrete seams or lessons learned that shifted, and tighten the next phase's pre-grilling frontier to match the actual implemented code.
3. **Close the parent spec issue** on `Cruel/nt` after recording the accepted revision on `refactor/spatial-presentation`. Do not merge to `master` as part of routine phase closure.
4. **Start the next phase in a fresh conversation** using the doc list at the top of this file and run `grill-with-docs` → `to-spec` → `to-tickets`.
