# Declarative Motion Tracks, Disposable Reactive Drivers, and Contract-First Composition Encapsulation

Status: accepted (2026-12-06, Phase 2 spatial presentation; #687).

Qualification: [Phase 2 certification ledger](../archive/reports/spatial-phase2-certification.md).

Amended by [ADR 0027](0027-animated-composition-inputs-and-ambient-motion-entries.md), an accepted design that is not implemented yet: Composition Inputs can be animated, and a Node holds several named ambient entries instead of one track.

## Decision

Establish five durable Phase 2 presentation boundaries over Phase 1's unified `Stage` / `Stage Node`
foundation (ADR `0003`):

1. **Pure seekable `Motion Track` ($f(t)$) in `noveltea_domain` vs. strictly `Disposable` `Reactive Driver`s:**
   - Authored **`Motion Track`s** live both inline on `Stage` and `Composition` records (keeping
     node-local choreography readable in one file for humans and AI agents) and as standalone
     reusable records under `records/motion-tracks/` (unlocking project-wide presets across Stages,
     Compositions, and Scenes).
   - `Motion Track` time uses integer milliseconds (`0..86_400_000`), requiring positive `duration > 0`
     for `loop` and `ping-pong` (0 ms allowed only for instant `once` tracks), positive `periodMs`
     (`1..86_400_000`) on `oscillate`, and positive finite `playbackRate` (`(0, 64]`). Complexity
     bounds cap each track at `64` segments, `256` keyframes, `64` stagger targets per segment, `32`
     markers, and `16` nesting levels. Standalone tracks target `self` or relative descendant node
     paths; inline tracks target local node paths. Evaluation is a pure, deterministic,
     random-access function $f(t)$ inside `noveltea_domain`, supporting `sequence`, `parallel`,
     `stagger`, `keyframes` (transform `position`/`scale`/`pivot` linear `Vec3`; `rotationDeg` via
     unit-quaternion shortest-path SLERP; `visible` left-continuous step; `opacity` linear clamped
     `[0, 1]`; numeric `Material Parameter` linear; color `Material Parameter` linear RGBA clamped
     `[0, 1]`), an analytic **`oscillate`** segment (exact sine wave with period, amplitude, phase,
     axis/kind, and local vs. viewport/reference-space units), `markers`, `loop`
     (`once | loop | ping-pong`), `blend` (`replace | additive`), and `clock`
     (`gameplay | unscaled`). Simultaneous writers targeting the same `(node, property)` within the
     same blend layer fail validation; `visible` and `pivot` are replace-only.
   - `noveltea_domain` remains backend-neutral. The dependency-free `twink::math` and
     `twink::evaluation` components of the certified Twink v0.2 series are approved as private implementation
     dependencies for pure math, typed immutable animation definitions, and pure traversal. The
     certified dependency cutover (#701) pinned v0.2.0; #704 adopts the recertified v0.2.1
     after upstream reactive projection optimization #16. The subsequent v0.2.2 pin improves
     reactive projection and reuses step coefficients without changing the ownership boundary.
     #702 privately links `twink::math`
     for the domain reactive solvers, and #703 migrates the Motion Track evaluator. No full
     `twink::twink`, Player, Manager, Binding, callback or playback-header dependency is admitted
     to the domain. Public domain interfaces and authored/persisted records remain NovelTea-owned.
     `TweenService` continues backing finite operations under `PresentationCoordinator` authority.
     Prepared definitions do not own clocks, dispatch gameplay signals or mutate state.
     See [module boundary policy](../architecture/MODULE_BOUNDARY_POLICY.md) and
     [migration parity contracts](../archive/reports/TWINK_MIGRATION_BASELINE.md).
   - **`Reactive Driver`s** (`pointer-parallax`, `spring`, `smooth-damp`, `noise-drift`) are
     strictly non-seekable `Disposable` realization filters evaluated after `Motion Track`s. They
     never serialize into saves, reset cleanly on Load/Rollback/unmount, clamp `dt <= 100 ms` per
     clock domain, seed `noise-drift` deterministically from the durable node key, snap neutrally
     (zero offset) during static timeline scrubbing, and cannot mutate `SessionState` or emit
     gameplay `Composition Signal`s.
   - **Pre-driver neutral gameplay picking:** Gameplay `Input Region` hit transforms derive strictly
     from **pre-`Reactive Driver` evaluated transforms** (excluding reactive offsets on both the
     node and its ancestors), guaranteeing that non-reconstructible driver offsets can never shift
     live gameplay click targets or violate ADR `0003`'s Replay / `CheckpointBoundary` contract.

2. **Split `replace` / `additive` evaluation precedence, exact analytic oscillation, and Save/Rollback classification:**
   - Stage Node transform evaluation runs in exact order:
     `Authored Base` → `Desired Override` → `Motion Track (replace)` → `Finite Operation` →
     `Motion Track (additive)` → `Disposable (Reactive Driver / Editor drag / Lua probe)` →
     `Parent mat4`.
   - Additive transform composition applies translation via `+`, rotation via normalized quaternion
     multiplication ($q_{\text{base}} \cdot q_{\text{delta}}$), and scale via component
     multiplication ($s_{\text{base}} \odot s_{\text{delta}}$). Placing additive tracks after
     `Finite Operation` lets ambient breathing/bobbing compose smoothly atop Scene moves instead of
     freezing mid-slide.
   - Legacy lowered `SpriteOscillation` on `core::Visual` remains active until live `Motion Track`
     realization lands, then lowers onto the analytic `oscillate` `Motion Track` segment (preserving
     exact sine math, viewport-relative offsets, quad-center pulse around current raster bounds, and
     reset epochs) and is retired in the same slice — while raster-frame `SpriteTrack` and UV
     `scroll_per_second` remain on `core::Visual` as raster/UV features.
   - **Save/Rollback split & finite terminal policy:** Ambient/looping `Motion Track`s store only
     their active binding/state (`disabled` or `{track, enabled, playbackRate}`) in `Desired
     Presentation State`; elapsed phase $t$ is strictly `Disposable` (matching raster `Animation`
     epochs) and restarts cleanly at phase 0 on Save/Load or Rollback. One-shot Scene/Dialogue
     motion cues (`stage-motion`) lower onto `PresentationCoordinator` as finite `Presentation
     Operation`s honoring `skippable`, `clock`, `CheckpointClass`, and an explicit `persistence`
     policy:
     - `commit`: commits the track's evaluated terminal values (`t = duration`) into `Desired
       Presentation State` on the target revision at operation admission while interpolating visually
       across `[0, duration]`, so natural completion, `Skip`, and `PresentationOperationReplaced`
       leave identical, frame-rate-independent desired state.
     - `transient`: leaves `Desired Presentation State` unchanged and releases cleanly back to
       underlying desired state on natural completion, `Skip`, or `PresentationOperationReplaced`.
   - **In-place V1 `save-file` & `sc2:` hash projection:** Per `SCHEMA_VERSION_POLICY.md`
     (pre-release `development` lifecycle, compatibility version 1), Phase 2 extends `save-file` V1
     `stageNodes` rows in one canonical seven-key shape (`{"owner", "slot", "address", "transform",
     "feature", "motion", "compositionInputs"}`) with canonical nullable `motion` and
     `compositionInputs` members (requiring at least one of `{transform, feature, motion,
     compositionInputs}` to be non-null and rejecting unknown keys or replaced 5-key rows
     fail-closed). `compiled_project_save_contract()` retains the `sc2:` prefix and omits
     absent/empty `motionTracks` and empty Composition `inputs`/`signals` from its canonical
     projection so unchanged projects (with or without Phase 1 Compositions) keep bit-identical
     `sc2:` hashes.

3. **Semantic timing authority for gameplay markers, checkpoint barriers, replacement & Replay:**
   - Pure pose evaluation $f(t)$ never dispatches gameplay signals.
   - **Gameplay-routable marker `Composition Signal`s are confined strictly to finite
     `PresentationCoordinator` `stage-motion` operations.** Markers on ambient looping tracks are
     strictly visual/timeline annotations and never dispatch gameplay signals, preventing disposable
     ambient phase resets from breaking Save, Rollback, Skip, or Replay.
   - **Checkpoint barrier & restore/Replay invariance:** Any finite `stage-motion` operation that is
     `await`ed **or** whose track declares at least one gameplay-routable marker (`signal != null`)
     is classified as **`CheckpointClass::CausalBarrier`** (never `Disposable`), holding a
     `PresentationCheckpointBarrierSource` for its entire lifetime. No Save or Rollback checkpoint
     can be promoted while it is in flight: `Retained Save` captures the last valid checkpoint
     strictly *before* operation start (restoring replays cleanly from before any marker crossed),
     and `Deferred Save` waits until operation termination clears the barrier (restoring resumes
     strictly *after* the operation and never re-fires already-crossed markers). Deterministic
     Replay records resolved semantic marker signal dispatches as typed boundary outcomes (or
     replays from the pre-operation checkpoint), guaranteeing zero duplicate delivery.
   - **Crossing order, `Skip`, and `PresentationOperationReplaced`:** During a finite `stage-motion`
     operation, marker crossings evaluate strictly over `(t_prev, t_curr]` (admitting `t = 0` on
     operation start) in deterministic `(timeMs, authoredOrder)` order with per-operation duplicate
     suppression. `Skip` dispatches remaining uncrossed markers in order before terminal settlement.
     **Replacement (`PresentationOperationReplaced`)** cancels the superseded operation immediately
     **without dispatching remaining uncrossed markers** (clearing its `CausalBarrier` cleanly
     while already-dispatched markers stay processed). Static timeline scrub enforces a verified
     zero-dispatch rule.
   - `Input Region` `Composition Signal`s carry the exact mounted instance's durable `StageNodeKey`
     and validated typed payload. If both an awaiting Scene `wait` (`waitKind: 'composition-signal'`)
     and a Room Exploration Stage-mount binding match the same emitted signal, **Scene Flow wait
     takes precedence** (matching `Layout Signal` / Flow ownership), and stale or unmounted
     occurrences are rejected.

4. **Strict Contract-first `Composition` encapsulation & complete static resource closure (including Scene operands):**
   - A `Composition` declares a typed **`Composition Contract`**:
     - **`inputs`**: Explicit `CompositionInputType` covering `boolean`, `integer`, `number`,
       `string`, `enum` (non-empty string list), `color` (`#RRGGBB` / `#RRGGBBAA`), `vec2`, `vec3`,
       and typed resource refs (`asset(allowedKinds)`, `animation`, `material`, `motion-track`),
       each with a required default and optional editor UI hints.
     - **`signals`**: Named typed declarations with explicit typed payload fields matching the
       `CompositionInputType` value domain.
   - Mounting Stages override only the mount node's own transform/visibility and the `Composition`'s
     declared `inputs` (author-time or via `Desired Presentation State` / `set-composition-inputs`),
     never arbitrary private descendant child paths. Viewport editing on a mounted instance edits
     only the mount node or explicitly exposed invertible direct `vec2`/`vec3` transform-bound
     inputs; private internal nodes remain read-only in the Stage viewport and are edited in
     `CompositionEditor`.
   - **Complete static resource closure:** All `stage-motion` and `set-composition-inputs` resource
     operands in Scenes must be statically enumerable compiled references. One `FeatureContractGraph`
     indexes distinct root sets: **declared package/feature roots** (Stage/Composition defaults,
     mounts, forwarded inputs, and Scene cue operands — feeding Validation, Package Inclusion,
     Speculative Prefetch, and `spatial-3d` `compiledFeatures` derivation) and **exact effective
     candidate roots** (feeding `MandatoryAssetGate`, Runtime Demand, and Residency — failing closed
     on any reference outside the admitted closure, including on Restore). Existing 16-depth /
     128-level / 65,536-node expansion bounds apply uniformly during nested input forwarding.
   - Scene Flow interacts with `Composition`s through the same canonical pattern as `Layout`s:
     `stage-motion`, `set-composition-inputs`, and `wait` (`waitKind: 'composition-signal'`,
     extending `SceneSemanticWaitTarget` and the Flow save codec with durable mounted-instance
     matching), while Stage mounts may bind emitted `Composition Signal`s to Room Features/Exits for
     Exploration.

## Considered Options

- **Route `Motion Track` through `TweenService` / mutable Twink playback:** Rejected because
  scrubbable timelines need pure $f(t)$ evaluation in `noveltea_domain`. Twink's newer
  independent evaluation component supplies that capability without Player or Manager.
- **Admit `twink::twink` into `noveltea_domain`:** Rejected to preserve `noveltea_domain`'s
  pure, backend-neutral boundary in `CheckModuleBoundaryPolicy.cmake`; admitting only the
  independently consumable math and evaluation components avoids playback coupling.
- **Allow ambient looping `Motion Track` markers to fire gameplay signals (or serialize ambient
  phase):** Rejected because ambient phase is disposable realization (ADR `0003`); serializing
  millisecond ambient phase bloats saves and couples gameplay checkpoints to decorative loops,
  whereas allowing resettable phase to drive Flow breaks Save, Rollback, Skip, and Replay.
- **Allow `Reactive Driver` offsets to shift live `Input Region` hit transforms:** Rejected because
  non-reconstructible filter state changing live click targets violates ADR `0003`'s Replay /
  `CheckpointBoundary` rule even when resolved targets are recorded post-click.
- **Approximate legacy `SpriteOscillation` sine waves with cubic keyframes:** Rejected because
  analytic `oscillate` segments preserve exact sine wave timing, viewport-relative offsets, and
  quad-center scaling with zero approximation drift.
- **Allow arbitrary descendant child-path overrides on `Composition` mounts (Godot "Editable
  Children" / Unity prefab overrides):** Rejected because refactoring a `Composition`'s internal
  node hierarchy would silently break mounted overrides, Save keys, and `#669`'s incremental
  `StageTransformDelta` certification, and would weaken the typed contract for AI agents.
- **Bump `sc2:` → `sc3:` on `save-file` V1 extension:** Rejected because NovelTea is unreleased
  (`SCHEMA_VERSION_POLICY.md` keeps `development` contracts at version 1) and omitting empty Phase 2
  fields from `compiled_project_save_contract()` avoids unnecessary churn across unchanged golden
  fixtures while still hashing Phase 2 definitions strictly.

## Consequences

- `StageEditor` and `CompositionEditor` share one deterministic resident scrub playhead over
  `FocusedPreviewPresenter` (`evaluate_motion_track(track, t)` with zero driver offsets and zero
  signal dispatch), with zero editor-only animation model or divergence from player evaluation.
- Packaging and `spatial-3d` feature derivation stay airtight even when a resource or 3D-dependent
  asset is referenced exclusively by a Scene `set-composition-inputs` or `stage-motion` cue.
- Future phases (`TextNode` in Phase 3, Lua `StageController` in Phase 4, `.glb` `Model` / `Light` /
  `Particle` attachments in the 3D Track) can be animated by `Motion Track` and exposed through
  `Composition Contract` inputs without redesigning transform precedence, marker ownership, Save
  restoration, or dependency closure.
