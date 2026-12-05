# Replace specialized world presentation families with a unified spatial Stage runtime

Status: accepted (Phase 1 spatial foundation; 2026-12-02, #664).

## Decision

Replace NovelTea's five specialized world presentation families (`Background`, `Actor`,
`Interactable`, `Prop`, `Environment`), their parallel `RuntimePresentationSnapshot` vectors,
`WorldPresentationBackend`, and family-indexed `MaterialOccurrence` /
`FinitePresentationOperation` unions with one unified, hierarchical **`Stage`** / **`Stage Node`**
presentation runtime built over a decoupled **`RenderHost`** and modular **Feature Modules**.

Existing VN domain concepts (`Room`, `Character`, `Interactable`, `Scene`, `Dialogue`, `Hotspot`,
`Verb`) remain intact as high-level semantic authoring and gameplay layers, but lower directly
into `Stage Node` trees at projection time rather than owning separate rendering families.

Key foundational invariants locked in across Phases 1–5:

- **Unified `Stage Node` with typed attachments (not an ECS):** Every node carries an
  explicit three-tier identity model: (1) immutable **authored record/node identity**, (2) a
  **durable restorable occurrence key** (`PresentationOwner` projected through existing
  `SavedPresentationOwner` remap and `Shell` exclusion rules + Stage mount-slot ID + ordered
  `Composition` instance path segments + **terminal node ID/path**, distinguishing sibling direct
  nodes and sibling children under the same `Composition` instance, persisted in saves and
  rebound to a fresh live occurrence on restore, with missing/removed saved paths diagnosed and
  dropped cleanly), and (3) a **live monotonic handle generation** (`StageOccurrenceId`,
  preserved across recomposition and invalidated immediately on unmount/remount so stale runtime
  or Lua handles never resolve to subsequently remounted instances). Each node owns a 2D/3D
  `Transform` (`Vec3` position/scale, internal quaternion rotation with SLERP and authored Euler
  YXZ degrees, pivot, and `billboard: none | y_axis | full`) and sparse typed attachments
  (`Visual`, `Mesh`, `Camera`, `Input Region`, `LayoutSurface` in Phase 1; future `Text`,
  `Light`, `AudioSource`, and `Controller` remain design notes until their consuming phases land).
- **Authored Stage entry points & Room mounting:** Opt-in authored Stages and Compositions live in
  `records/stages/<id>.yaml` and `records/compositions/<id>.yaml`. `Room` gains an optional ordered
  `stages:` mount list with explicit mount-slot IDs where **list order is the sole stacking
  order** (no duplicate numeric stacking field). A legacy `Room` with no `stages:` continues
  lowering its existing fields into one default `2D Canvas` Stage unchanged; a `Room` with
  `stages:` mounts those ordered Stages while preserving the distinction between `Current Room`
  (admits Exploration) and `Scene`-staged Rooms (presentation-only). `Scene Stage` remains the
  Scene's Stage-selection policy (`inherited` | `staged-room` | `blank`).
- **Explicit dual coordinate spaces and multi-Stage composition:** Each `Stage` is spatially
  homogeneous — either `2D Canvas` (NovelTea's Y-down reference frame with explicit
  `PresentationPlane` + integer painter ordering plus `zpos`/`zzoom` parallax) or `3D World`
  (right-handed Y-up, 1 unit = 1 meter matching glTF 2.0, with hardware depth testing for opaque
  geometry and back-to-front sorting for transparent/billboarded content). `Stage` is **not** a
  global singleton: `RuntimePresentationSnapshot` publishes an ordered list of Stage outputs that
  compose across coordinate spaces (e.g., `3D World` Stage beneath a `2D Canvas` foreground Stage
  beneath Screen UI) while preserving independent `Current Room`, `Scene Invocation`, `Session`,
  and `Shell` ownership lifetimes. Screen UI wins input precedence per `LayoutInputMode`; among
  overlapping Stage outputs, the topmost admitting output receives pointer queries.
- **Projection-agnostic cameras with single pose ownership:** `Camera` is a `Stage Node`
  attachment whose spatial pose comes solely from its owning `Stage Node` `Transform` (no second
  camera position/orientation store), paired with one of three projection configurations:
  `Canvas2D`, `Orthographic3D` (isometric/stylized 3D), or `Perspective3D`. A `Stage` publishes
  an ordered list of camera-to-viewport outputs.
- **Pooled `Render Surface`s with validated pass dependencies:** `RenderHost` owns a pooled
  `Render Surface` registry (bounded pool cap with structured exhaustion diagnostics, one producer
  per surface per frame) usable for Stage transitions, `2D Canvas` group `flatten` / grid-mesh
  shaders (Phase 1; 3D group flattening deferred), and world-projected `LayoutSurface`s — and
  bindable as a `Material` texture sampler input. Surface passes follow validated acyclic
  producer-before-consumer scheduling (rejecting cyclic dependencies and same-pass feedback), with
  explicit ownership, resize, invalidation, missing-producer/recycled-target diagnostics, and
  premultiplied-alpha / color-space sampling conventions.
- **Generalized spatial `Input Region` picking and diegetic Layouts:** World picking resolves
  pointers to a structured `SpatialHitResult` carrying required `Stage Node` identity,
  `Input Region` identity, local and world intersection positions, 3D ray distance (when in 3D),
  and optional UV coordinates and surface normal (when applicable — so untextured collision
  shapes work cleanly alongside 2D alpha masks and textured meshes). World-projected RmlUi
  `LayoutSurface`s consume UV hit coordinates, participate in centralized cursor arbitration
  (`cursor: none` while hovered, restored on exit), and emit `pointer_leave` on ray exit.
- **Four-tier state separation & Phase 1 evaluation ceiling:** Separate (1) immutable Authored
  Definition, (2) Mounted Instance, (3) authoritative Desired State (`SessionState`), and
  (4) disposable Evaluated/Realized State. In Phase 1, evaluation executes Authored Base → Desired
  Override → existing Finite Operations → Disposable overrides exercised in Phase 1 (Editor
  viewport drag and the internal test-only Lua probe) → parent `mat4` transform. Seekable
  `MotionTrack` (`f(t)`, replace or additive) and non-seekable stateful `ReactiveDriver`
  (`Disposable`) are reserved extension slots implemented in Phase 2 rather than dead Phase 1
  scaffolding. Transient controller overrides never directly mutate authoritative state; permanent
  desired-state mutations commit only through queued `RuntimeCommandGateway` boundary commands.
- **Six-axis runtime invariance:** Every spatial primitive honors Save/Load reconstruction from
  `DesiredPresentationState`, Rollback without serializing Lua/GPU/filter state, deterministic
  preview scrubbing (seekable tracks only; stateful drivers snap neutrally), semantic Skip,
  deterministic Replay, and `Gameplay` vs. `UnscaledPresentation` Pause clocks. Transient
  `Disposable` visual behavior affecting hit-testing must never undermine deterministic gameplay
  replay: replay records resolved semantic interactions / typed boundary inputs where necessary,
  and any stateful visual behavior affecting gameplay outcomes requires explicit reconstructible
  or `CheckpointBoundary` semantics.
- **Atomic publication & asset lease invariants across all Stages and Feature Modules:** Preserve
  NovelTea's mandatory asset readiness (`MandatoryAssetGate`), atomic presentation publication,
  and candidate/current/predecessor `AssetLease<T>` contracts across every `Stage` and Feature
  Module (not only transitions). Failed resource preparation must leave the previously committed
  presentation intact.
- **2D performance preservation:** Ordinary `2D Canvas` projects must not suffer meaningful
  performance regressions from the spatial generalization — avoiding unnecessary render passes,
  depth-buffer allocations on pure 2D Stages, `QuadBatch` draw-merging degradation, or per-frame
  Stage tree reconstruction on unchanged snapshots.
- **Backend-neutral Feature Contracts vs. GPU Feature Modules & compiler-derived capabilities:**
  Preserve `MODULE_BOUNDARY_POLICY.md` strictly so `noveltea_domain`, `noveltea_content`,
  `noveltea_runtime`, and the headless `noveltea` CLI never depend on `bgfx` or graphical
  realization. Split every attachment kind into: (a) a backend-neutral **Feature Contract**
  (data model, validation, one shared backend-neutral dependency graph consumed distinctly by
  Validation, Package Inclusion, Mandatory Readiness, Speculative Prefetch, Runtime Demand, and
  Residency with bounded `Composition` recursion cycle/depth checks, plus compiler-derived
  `requiredFeatures` / `compiledFeatures` such as `spatial-3d` — distinct from OS permission
  `capabilities` — derived automatically from the compiled closure including nested `Composition`s),
  and (b) an engine-layer **Feature Module** consuming `RenderHost`'s `RenderPassContext` (bgfx
  lifecycle, view/pass scheduling, pooled `Render Surface`s, `BgfxMaterialBinder`, indexed and
  transient dynamic mesh submission, GPU asset preparation, picking, and devtools). Older 2D
  projects derive zero optional `compiledFeatures` and remain unaffected.

## Considered Options

- **Keep the 5 world families and bolt `StageNode` on as a 6th parallel family:** Rejected because
  maintaining parallel snapshot vectors, dual backends, and translation adapters across
  `WorldPresentationBackend` (3,069 LOC), `world_transition.cpp`, and `feature_state.hpp` would
  create lasting legacy bloat and force a second rewrite when `MotionTrack` and `Composition` land.
- **Adopt a general-purpose ECS or full 3D engine architecture:** Rejected because NovelTea's
  semantic VN identity model (`Character`, `Interactable Instance`, `Room`) must remain strictly
  separate from transient visual realization, and full PBR/physics/navmesh complexity is out of
  scope.
- **Single Y-up or single Y-down coordinate space everywhere:** Rejected to avoid breaking
  existing 2D reference-frame coordinates/RmlUi or introducing permanent glTF axis inversions for
  3D content.

## Consequences

- `RuntimePresentationSnapshot`, `WorldPresentationBackend`, `WorldTransitionBackend`,
  `MaterialOccurrence`, `FinitePresentationOperation`, `FocusedPreviewPresenter`,
  `DevtoolsWorldSnapshot`, and `save_state_codec/presentation_codec.cpp` are cleanly replaced or
  generalized onto `Stage` / `Stage Node` in Phase 1. Because `compiled_project_save_contract`
  hashes gameplay definitions rather than presentation codec wire shape alone, the cutover bumps
  the save-contract prefix (`sc1:` → `sc2:`) and enforces strict V1 presentation codec rejection
  across native and TypeScript producers/readers/fixtures per `SCHEMA_VERSION_POLICY.md` (no dual
  legacy save path; zero parallel legacy runtime survives Phase 1 acceptance).
- Phase 1 establishes the minimum `Composition` foundation (reusable `Stage Node` subtree, nested
  instancing with bounded expansion depth and cycle rejection, stage- and instance-qualified
  identities, independent desired overrides, and backend-neutral dependency/feature closure),
  while deferring richer typed contracts (`inputs`/`signals`), bindings, motion tracks, focused
  scrubbable previews, and dedicated authoring UI to Phase 2.
- Existing `Room` YAML records remain valid in Phase 1 and lower directly into `Stage Node`s at
  projection time, preserving existing authored Room YAML and `compose` Lua hook names so
  `tests/projects/feature-lab` stays an unbroken regression baseline while additive spatial YAML
  unlocks 2.5D and minimal 3D authoring immediately.
- Future extensions (`.glb` models, 3D/Spine/Live2D `CharacterPresentationProfile` kinds,
  bgfx particles, 2.5D/3D `Light` attachments and shadow passes, `TextNode`, and mount-owned Lua
  `StageController`s) plug cleanly into the Phase 1 Feature Module and `RenderHost` seams without
  modifying core presentation or session ownership.
