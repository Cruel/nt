# Replace specialized world presentation families with a unified spatial Stage runtime

Status: proposed (Phase 1 spatial foundation).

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
  exact stage- and instance-qualified path identity (`PresentationOwner` + mounted `Stage`
  instance/occurrence identity + ordered path segments, distinguishing multiple mounted Stages
  under the same owner, preventing stale runtime handles from resolving to subsequently remounted
  instances, and supporting multiple independent nested `Composition` instances), a 2D/3D
  `Transform` (`Vec3` position/scale, quaternion rotation with SLERP internally and Euler degrees
  in authoring, pivot, and `billboard: none | y_axis | full`), and optional typed attachments
  (`Visual`, `Mesh`, `Camera`, `Input Region`, `LayoutSurface`, `Text`, `Light`, `AudioSource`,
  `Controller`).
- **Explicit dual coordinate spaces and multi-Stage composition:** Each `Stage` is spatially
  homogeneous — either `2D Canvas` (NovelTea's Y-down reference frame with explicit
  `PresentationPlane` + integer painter ordering plus `zpos`/`zzoom` parallax) or `3D World`
  (right-handed Y-up, 1 unit = 1 meter matching glTF 2.0, with hardware depth testing for opaque
  geometry and back-to-front sorting for transparent/billboarded content). `Stage` is **not** a
  global singleton: `RuntimePresentationSnapshot` publishes an ordered list of Stage outputs that
  compose across coordinate spaces (e.g., `3D World` Stage beneath a `2D Canvas` foreground Stage
  beneath Screen UI) while preserving independent `Current Room`, `Scene Invocation`, `Session`,
  and `Shell` ownership lifetimes.
- **Projection-agnostic cameras with single pose ownership:** `Camera` is a `Stage Node`
  attachment whose spatial pose comes solely from its owning `Stage Node` `Transform` (no second
  camera position/orientation store), paired with one of three projection configurations:
  `Canvas2D`, `Orthographic3D` (isometric/stylized 3D), or `Perspective3D`. A `Stage` publishes
  an ordered list of camera-to-viewport outputs.
- **Pooled `Render Surface`s with validated pass dependencies:** `RenderHost` owns a pooled
  `Render Surface` registry usable for Stage transitions, group `flatten` / grid-mesh shaders,
  and world-projected `LayoutSurface`s — and bindable as a `Material` texture sampler input.
  Surface passes follow validated acyclic producer-before-consumer scheduling (rejecting cyclic
  dependencies and same-pass feedback), with explicit ownership, resize, invalidation, and
  premultiplied-alpha / color-space sampling conventions.
- **Generalized spatial `Input Region` picking and diegetic Layouts:** World picking resolves
  pointers to a structured `SpatialHitResult` carrying required `Stage Node` identity,
  `Input Region` identity, local and world intersection positions, 3D ray distance (when in 3D),
  and optional UV coordinates and surface normal (when applicable — so untextured collision
  shapes work cleanly alongside 2D alpha masks and textured meshes). World-projected RmlUi
  `LayoutSurface`s consume UV hit coordinates, participate in centralized cursor arbitration
  (`cursor: none` on hover), and emit `pointer_leave` on ray exit.
- **Four-tier state separation & layered evaluation:** Separate (1) immutable Authored Definition,
  (2) Mounted Instance (path-qualified), (3) authoritative Desired State (`SessionState`), and
  (4) disposable Evaluated/Realized State. Evaluate node/material properties in deterministic
  precedence: Authored Base → Desired Override → seekable `MotionTrack` (`f(t)`, replace or
  additive) → non-seekable stateful `ReactiveDriver` (`Disposable`) → transient controller
  override (`Disposable`) → parent `mat4` transform. Transient controller overrides and
  non-committing `MotionTrack` samples never directly mutate authoritative state; permanent
  desired-state mutations must commit through queued `RuntimeCommandGateway` boundary commands.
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
  (data model, validation, deterministic dependency enumeration across Package Inclusion,
  Validation, Mandatory Readiness, Speculative Prefetch, Runtime Demand, and Residency, plus
  compiler-derived required capability flags such as `spatial-3d` derived automatically from the
  compiled dependency closure including nested `Composition`s), and (b) an engine-layer
  **Feature Module** consuming `RenderHost`'s `RenderPassContext` (bgfx lifecycle, view/pass
  scheduling, pooled `Render Surface`s, `BgfxMaterialBinder`, indexed and transient dynamic mesh
  submission, GPU asset preparation, picking, and devtools). Older 2D projects derive zero
  optional capability requirements and remain unaffected.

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
  generalized onto `Stage` / `Stage Node` in Phase 1 (breaking incompatible save contracts per
  `SCHEMA_VERSION_POLICY.md`, with zero dual legacy runtime paths).
- Phase 1 establishes the minimum `Composition` foundation (reusable `Stage Node` subtree, nested
  instancing, stage- and instance-qualified identities, independent desired overrides, and
  backend-neutral dependency/capability closure), while deferring richer typed contracts
  (`inputs`/`signals`), bindings, motion tracks, focused scrubbable previews, and dedicated
  authoring UI to Phase 2.
- Existing `Room` YAML records remain valid in Phase 1 and lower directly into `Stage Node`s at
  projection time, preserving existing authored Room YAML and `compose` Lua hook names so
  `tests/projects/feature-lab` stays an unbroken regression baseline while additive spatial YAML
  unlocks 2.5D and minimal 3D authoring immediately.
- Future extensions (`.glb` models, 3D/Spine/Live2D `CharacterPresentationProfile` kinds,
  bgfx particles, 2.5D/3D `Light` attachments and shadow passes, `TextNode`, and mount-owned Lua
  `StageController`s) plug cleanly into the Phase 1 Feature Module and `RenderHost` seams without
  modifying core presentation or session ownership.
