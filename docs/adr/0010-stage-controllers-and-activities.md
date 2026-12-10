# Mount-Owned Stage Controllers, Modal Stage Activities, Session-Mounted Stages, and Spatial Clickability Verification

Status: accepted (2026-12-10; Phase 4 spatial presentation runtime; follows Room–Stage ownership in ADR `0008`). Functional acceptance under the maintainer-approved reduced certification scope in [the Phase 4 ledger](../architecture/certifications/spatial-phase4-certification.md); the separate qualification follow-up `#757` was closed by maintainer direction without running the deferred gates.

## Decision

Establish seven durable Phase 4 architectural boundaries that promote NovelTea's internal Stage Lua
probe into a general-purpose programmable presentation and interactive activity layer without
compromising `MODULE_BOUNDARY_POLICY.md`, Save/Rollback/Replay invariance (ADR `0003`), or
headless `noveltea test run` determinism:

1. **First-class `Controller` `StageAttachment` with subtree-scoped lifetime & per-occurrence Lua isolation:**
   - `Stage Controller` is authored as a typed `Controller` attachment on `Stage Node` (at most one
     per node, valid on both `Stage` and `Composition`), referencing a certified project Lua script
     module plus `clock: gameplay | unscaled` (default `gameplay`), optional `fixedStepMs` in
     `[8, 250]` (with clamped frame `dt <= 50 ms`, `maxFixedSubsteps = 8`, and deterministic excess
     accumulator drop including zeroing the fractional remainder on overload), optional
     `maxTransientNodes` (default `512`, bounded by a hard engine aggregate cap of `2048`),
     optional `activityContract` (only on nodes inside a `Stage`, and at most one `activityContract`
     node per `Stage`), and optional explicit `dependencies`.
   - Controller lifetime is bound 1:1 to its owning node's live `StageOccurrenceId`, so controllers
     on `continuous` Stages (ADR `0008`) and Session-mounted Stages survive Room transitions
     without remounting, while `room-local` and Scene-owned controllers tear down deterministically
     on unmount.
   - `Stage Controller` scripts execute in a dedicated presentation-side `ScriptRuntime` owned on
     the host/presentation layer (`Engine` / `FocusedPreviewPresenter`; `noveltea_runtime` never
     ticks controllers). Each live controller occurrence creates a fresh `ScriptEnvironmentHandle`
     and instantiates **both its entry controller chunk and every `import(...)` helper module**
     inside that occurrence's environment (never sharing a VM-global module export cache across two
     occurrences, so helper-local mutable upvalues cannot leak between instances), and every
     callback executes under a bounded Lua instruction/time guard.
   - Node handles exposed through `ctx` (`ctx:node(relativePath)`, `ctx:root()`) are opaque,
     stale-checked, and scoped strictly to the controller's own mounted subtree. `commit_transform()`
     persists the controller's evaluated local transform only for writable authored non-private
     `Stage Node`s (rejecting transient nodes and ADR `0005` private `Composition` internals).

2. **Activity-wide read-only authority & callback-buffered ambient commands (live / mock / Replay parity):**
   - **Ambient and Session-mounted `Stage Controller`s** execute under
     `RuntimeCapabilityProfile::StageControllerAmbient` (non-yielding): read queries run against
     the committed `RuntimeSession` snapshot, while all authoritative gameplay commands issued
     during a callback (`set_prop`, `unset_prop`, `commit_transform`, `interactables.*`,
     `characters.*`, `emit_signal`, `stages.mount`/`unmount`, `layouts.*`, `audio.*`, plus **at
     most one trailing Flow/navigation transition** `navigation.via_exit` / `flow.*`) are
     **buffered into a callback-local ordered batch** rather than mutating `SessionState`
     synchronously mid-callback:
     - If the callback throws an unhandled Lua error or exceeds its instruction budget, the
       **entire buffered batch is discarded** (zero partial `SessionState` writes), the occurrence
       is quarantined, and one structured Console/DevTools diagnostic is emitted.
     - On clean callback return, `GameHost` submits the ordered batch as one typed
       `ControllerCommandBatchInput` (`RuntimeInputMessage`) into `RuntimeSession::dispatch()` at
       the host step boundary (never mid-render), emitting a non-fatal Console/DevTools hygiene
       warning on consecutive-frame `SessionState` mutation spam inside `on_update` /
       `on_fixed_update`.
     - **Two-phase atomic dispatch:** Before mutating `SessionState` or starting any externally
       visible work (presentation/audio operations or navigation admission), `RuntimeSession`
       revalidates **every** command in the batch against current state, capability rules, and live
       owner/`StageOccurrenceId` keys. If any command fails revalidation, the **entire batch is
       rejected atomically** with zero `SessionState` writes, zero external side effects, and
       nothing recorded in Replay. If a trailing navigation/Flow command fails pre-commit
       `MandatoryAssetGate` admission, `RuntimeSession` rolls back the entire transaction's
       pre-commit writes (matching ADR `0008` atomic navigation rollback) and records nothing in
       Replay.
     - Deterministic Replay records and replays only **accepted** `ControllerCommandBatchInput`
       transactions at the runtime boundary while suppressing presentation-side ambient command
       submission during Replay (preventing double application and frame-cadence drift). Any
       controller-driven geometry that gates later gameplay reconstructs from explicit
       `commit_transform()` or committed `Property` writes recorded in that batch.
   - **Modal `Stage Activity` subtree & runtime background gate:** **Every** controller mounted
     anywhere inside a modal `Stage Activity`'s `Stage` (the primary `activityContract` node,
     secondary controllers on the same Stage, and nested `Composition` controllers) executes under
     `RuntimeCapabilityProfile::StageControllerActivity` (strictly non-yielding): **read-only
     gameplay queries** against the committed publication snapshot (`Definitions`, `Properties`,
     `Room`, `Character`, `Interactable`, `Game`, `TextLog`), full disposable subtree presentation,
     transient spawning, disposable SFX, and mount-scoped cursor. Only the primary activity
     controller may invoke `ctx:finish(outcome, payload)` or `ctx:cancel()`; secondary controllers
     cannot emit Room-routed gameplay signals or settle the activity. While
     `StageActivityFlowBlocker` is active, **every** non-activity controller (retained Room
     controllers, ordinary Scene controllers, and `duringModalActivity: visible` Session overlays)
     is downgraded to read-only gameplay authority, **and** `RuntimeSession::dispatch()` enforces a
     runtime admissibility gate rejecting any `ControllerCommandBatchInput` arriving from a
     non-activity controller (including batches already queued before modal entry) with a
     structured diagnostic. All authoritative gameplay consequences of a modal activity therefore
     pass through its declared `outcome` / `payload` bindings and the calling `Scene`, keeping
     branch, state, and checkpoint outcomes consistent across live execution, different-cadence
     Replay, Rollback, and headless `stage-activity-outcome` mocks.
   - Inside `FocusedPreviewPresenter`, both controller profiles run read-only preview queries,
     diagnose/reject persistent gameplay mutations cleanly, and capture emitted `Composition Signal`
     and `Stage Activity` outcomes strictly into the local Preview trace rather than live runtime
     dispatch.

3. **`Controller` evaluation precedence ahead of `Reactive Driver`, bounded expansion & hybrid static resource closure:**
   - Stage Node evaluation layers strictly as:
     `Authored Base` → `Desired Override` → `Motion Track (replace)` → `Finite Operation` →
     `Motion Track (additive)` → `Controller` → `Reactive Driver` → `Parent mat4`.
   - When nested controllers share a subtree, transforms and disposable property overrides evaluate
     parent-to-child so the **innermost (child) controller wins** on overlapping descendant writes;
     pointer dispatch walks innermost hit `Input Region` first. `Controller` transforms and transient
     `Input Region`s feed both rendering and CPU picking, while `Reactive Driver` stays
     post-picking visual-only (preserving ADR `0005`).
   - **Bounded transient spawning (`spawn_*`):** `ctx:spawn_node`, `ctx:spawn_sprite`,
     `ctx:spawn_mesh` (`box` / `plane`), `ctx:spawn_text`, `ctx:spawn_input_region`, and
     `ctx:spawn_composition` count the **full expanded node tree** before publication against both
     per-controller `maxTransientNodes` and the hard engine aggregate transient cap (`2048`,
     inheriting `SPATIAL_STAGE_CONTRACTS` depth/cycle limits). Spawned `Composition` targets in
     Phase 4 may not carry nested `Controller` attachments (keeping spawned subtrees pure
     visual/input geometry and avoiding recursive activation or presentation-only `Composition Signal`
     Replay holes). Exceeding a spawn cap fails closed cleanly by returning `nil, err` with zero
     partial nodes, leaving the previous frame and leases intact (distinct from unhandled Lua
     runtime errors, which quarantine the controller). Transient nodes and disposable SFX voices
     clean up strictly on actual unmount, Reset, Load, or Rollback—never on Save alone or on a Room
     transition that retains a `continuous` or Session-mounted Stage.
   - **Hybrid static resource closure (package closure vs. per-controller mount allowlist):**
     - Token-wise Lua source analysis extracts direct string-literal IDs from closed, documented
       controller/stage call positions (`spawn_sprite` `asset`/`animation`/`material`, `spawn_mesh`
       `texture`/`material` while treating `primitive` keywords `"box"`/`"plane"` as non-IDs and
       deriving `spatial-3d` even for primitive-only meshes, `spawn_text` `style`,
       `spawn_composition` `composition`, `play_sfx` first arg/`asset`, `cursor.set_image` first
       arg, `set_material` first arg, and `noveltea.stages.mount` second arg), recursively
       traversing statically referenced `import("<moduleId>")` helper closures (cycle-safe) into
       the owning controller's mount allowlist.
     - Explicit YAML `dependencies` on `Controller` (covering `assets`, `materials`, `animations`,
       `textStyles`, `compositions`, `audio`, and `stages`), `Composition` typed resource-ref
       `inputs`, `project.yaml` `sessionStages`, Scene `mount-stage` / `run-stage-activity`
       targets, and `LuaExplicitDependencies` (`additionalDependencies.targets` with
       `{ kind: "record", collection: "stages", id }` registered for script records and
       Scene/Dialogue/Interaction Lua steps in `authoring-lua-source-registry.ts`) supply dynamic
       references.
     - `FeatureContractGraph` separates package-wide inclusion & `compiledFeatures` derivation from
       each mounted controller's **exact admitted allowlist** prepared via `MandatoryAssetGate`;
       requesting an ID outside the controller's own allowlist fails closed at runtime even if the
       asset exists elsewhere in the package.

4. **Single-owner modal `Stage Activity` (`run-stage-activity`) scoped to viewport `Stage` mounts:**
   - `run-stage-activity` targets a `Stage` (`StageId`) containing **exactly one** `Stage Node`
     with a declared `activityContract` (giving completion authority, `inputs` delivery,
     `allowCancel`, and `escapeBehavior` one unambiguous owner; reusable `Composition`s run inside
     a thin wrapper `Stage`). Phase 4 scopes modal activities strictly to **viewport mounts**
     (full-screen or configured normalized viewport bounds), deferring diegetic in-world
     `Render Surface` interactive input forwarding to a follow-up.
   - **Pre-entry outer transaction & explicit settlement state machine:**
     - When `RuntimeExecutor` reaches `run-stage-activity`, it advances the Scene cursor to a
       resumable `SceneActivityPreEntryPosition` and settles that outer transaction cleanly so
       `RuntimeCheckpointService` captures an exact pre-entry retained checkpoint under
       `RUNTIME_EXECUTION_AND_CAPABILITY_SPEC` (re-entering `run-stage-activity` on restore without
       replaying earlier same-transaction writes), then installs `StageActivityFlowBlocker`
       (`CheckpointClass::CausalBarrier`) on the continuation step. Active
       `StageActivityFlowBlocker` state is illegal in persisted `save-file` V1 bytes and rejected
       fail-closed on decode.
     - `ctx:finish(outcome, payload)` and `ctx:cancel()` are buffered until clean callback return:
       if `on_mount` or any other callback calls `finish`/`cancel` and then throws before returning,
       the buffered terminal request is discarded and fault quarantine wins cleanly.
     - Terminal settlement handles every case explicitly (first valid correlated request wins;
       competing/stale requests rejected cleanly):
       - *Admission / mount failure:* rolls back without entering the activity (prior pixels and
         leases intact), clears barrier, and routes to `onFault` (or Flow fault if absent);
       - *Natural completion (`ctx:finish(outcome, payload)`):* validates `outcome` and scalar/value
         payload (`boolean | integer | number | string | enum`), applies optional payload-to-Property
         bindings, releases capture, unmounts activity, clears barrier, and branches to the matching
         `SceneStepId`;
       - *Cancelled (`ctx:cancel()` or `Escape`/Gamepad East under `escapeBehavior: cancel-activity`):*
         admitted only when `allowCancel: true`, releases capture, unmounts cleanly, and routes to
         the distinct `onCancel` branch;
       - *Faulted (primary controller quarantine):* releases capture, unmounts cleanly, clears
         barrier, and routes to the distinct `onFault` branch (or faults Flow cleanly if `onFault`
         is omitted, failing any pending Deferred Save with a typed diagnostic); secondary
         controller faults quarantine only that secondary controller;
       - *Owner exit / Reset / Load / Rollback:* terminates the activity, clears pointer capture
         and transient nodes/voices, and invalidates stale correlation handles;
       - *Semantic Skip:* modal activities are non-skippable by default (Skip is a no-op while
         active).

5. **Session-wide & dynamic `DesiredMountedStage` with explicit overlay input arbitration:**
   - `DesiredMountedStage` lives in `SessionState` (`Desired Presentation State`) keyed by
     `{ PresentationOwner, StageMountSlotId }` (idempotent replacement on matching key; ascending
     integer `order` with equal-order ties preserved via canonical array order — `mountSequence`
     reconstructed `0..N-1` on restore). `desiredMountedStages` is a **required** canonical array
     in `save-file` V1 `presentation` (encoded as `[]` when unused, matching `mountedLayouts`),
     while both native C++ and TypeScript `compiled_project_save_contract()` projections omit empty
     authored `sessionStages` / mount fields so unchanged projects preserve bit-identical `sc2:`
     hashes.
   - Multi-Stage compositing stacks bottom-to-top as Room Stages → Scene Stages / Modal
     `Stage Activity` → Session overlay Stages (below RmlUi Screen UI). During a modal
     `Stage Activity`, Session mounts with `duringModalActivity: hide` (default) do not render or
     admit input; mounts with `duringModalActivity: visible` render display-only with gameplay
     mutations downgraded to read-only and never steal input from the modal activity.
   - **Overlay miss pass-through & `HostInputRouter` priority:** Extend `StagePresentationBackend::pick`
     so a miss on a non-region/transparent pixel inside a **Session overlay Stage's** viewport
     falls through to admitting Stages underneath (while a hit on an eligible overlay `Input Region`
     consumes the click; hidden or faulted controllers never block lower Stages).
   - `HostInputRouter` routes in order `PlatformLifecycle → Devtools → RuntimeUi → MountedLayoutAdmission → FastForwardPresentation → Controller / Exploration`:
     - Controller input uses modality-specific Lua callbacks (`on_key_down`, `on_key_up`,
       `on_pointer_down`, `on_pointer_move`, `on_pointer_up`, `on_wheel`), rather than a
       generic `on_input` callback. Consumption and explicit pointer capture/release are separate.
     - Keyboard/gamepad events route exclusively to an active modal `Stage Activity` when present;
       otherwise they walk admitting unpaused controllers top-down (Session overlay descending
       `order` → Room/Scene stack top-to-bottom, innermost-to-outermost) until consumed, with
       `ctx.input:is_down` / `axis` reflecting held non-UI-consumed keys for any unpaused eligible
       controller.
     - Consumed DevTools/RmlUi events never leak into controller callbacks or `ctx.input` polling;
       focus loss, modal entry, or pause (`gameplay` clock) clears held keys and active pointer
       capture. `clock: unscaled` controllers still receive unpaused ticks/input during gameplay
       pause unless blocked by Modal/BlockGameplay UI or DevTools.
     - Gamepad East continues mapping to Shell Escape only outside a controller with
       `escapeBehavior: controller-input`; inside `controller-input` or `cancel-activity`,
       `Escape` / East follow the activity's declared policy while DevTools (`F10`) remains intact.

6. **Headless mock-outcome tests & sound three-state CPU spatial clickability verification:**
   - `records/tests/*.yaml` and the native CLI test catalog gain `stage-activity-outcome`
     (`outcome`, optional `payload`, optional `expectInputs` assertions) driving the exact same
     runtime-owned `StageActivityFlowBlocker` and `CompleteStageActivityInput` seam in headless
     `noveltea test run` (zero GPU or controller Lua execution).
   - CPU spatial clickability verification evaluates the settled **controller-neutral canonical
     Stage stack** (sharing multi-Stage overlay stack arbitration with live picking) at the project
     reference resolution using bounded multi-point/sliver candidate search, with pre-action
     sampling for `verifyClickable` (`primary-activate`, `open-verb-menu`), settled post-step
     sampling for `spatial-clickable`, and `noveltea test run --verify-spatial` sweeping all
     `primary-activate` and `open-verb-menu` steps.
   - **Sound three-state verdict (never conflating search exhaustion or tolerance edges with proven occlusion):**
     1. **`verified`** *(pass; optional provisional test-run-only warning when the target uses a
        custom Material shader or un-decoded target mask geometric fallback)*: at least one
        in-viewport candidate point/ray hits an eligible neutral `Input Region` unoccluded across
        the full admitting Stage stack (including `Canvas2D` `hit_tolerance_px` edge hits inside
        the viewport when not outranked by an exact hit).
     2. **`proven-unreachable`** *(hard test failure)*: definitively proven unreachable in the
        controller-neutral stack using the picker's **effective coverage** (including `Canvas2D`
        `hit_tolerance_px` dilation and exact-hit vs. tolerance-hit priority) — (a) zero eligible
        neutral `Input Region`s **and** not owned by/descended from a `Stage Controller` that can
        spawn or enable regions, (b) the region's effective coverage (including `Canvas2D`
        `hit_tolerance_px` reach) has empty intersection with the canonical viewport / frustum, or
        (c) an **exhaustive geometric coverage test** accounting for `hit_tolerance_px` and
        exact-hit priority proves zero unoccluded effective coverage remains against known-solid
        closer opaque geometry or blocking regions/overlays.
     3. **`inconclusive`** *(structured test-run-only warning, never polluting `noveltea validate`)*:
        (a) bounded candidate sampling hit only occluders without an exhaustive zero-area effective
        coverage proof (e.g., a thin exposed gap missed by the sampling budget, or a tolerance/exact
        priority boundary the exhaustive proof cannot resolve), (b) target has zero neutral
        `Input Region`s *but* sits under a live `Stage Controller` that can spawn/enable one, or
        (c) candidates were blocked only by an overlapping closer region whose raster mask
        (`alpha_mask` / `visual-alpha`) is un-decoded headlessly.
     - **Caller policy on `inconclusive`:** Pre-action `verifyClickable` / `--verify-spatial` logs
       the test-run warning and **proceeds** to dispatch the semantic action (avoiding false
       failures on valid games); explicit `spatial-clickable` expectations **fail on `inconclusive`
       unless `allowInconclusive: true`** is authored; rendered `runtime-ui` tests verify live
       controller-dependent or pixel-exact mask reachability.

## Considered Options

- **Allow direct `SessionState` mutations inside modal `Stage Activity` controllers (or secondary controllers mounted inside an activity Stage):** Rejected because direct writes mid-activity diverge across live play, different-cadence Replay, cancel/fault recovery, and `stage-activity-outcome` mocks. Enforcing read-only `StageControllerActivity` across the entire activity Stage subtree (and downgrading `duringModalActivity: visible` overlays to read-only) guarantees exact parity by construction.
- **Let `StageControllerAmbient` mutate `SessionState` synchronously mid-callback:** Rejected because synchronous `RuntimeCommandGateway` setters (such as `set_global_property`) cannot roll back if the callback subsequently faults, and re-running ambient Lua during Replay would double-apply mutations. Buffering ambient commands per callback into one atomic `ControllerCommandBatchInput` solves both fault atomicity and Replay deduplication cleanly.
- **Share cached module export tables across controller occurrences for `import(...)` helpers:** Rejected because helper modules can capture mutable local upvalues without mutating their export table; instantiating imported helper modules per controller occurrence prevents cross-instance state leakage completely.
- **Treat bounded clickability sampling exhaustion as `proven-unreachable`:** Rejected because a thin exposed gap can fall between finite grid samples; separating `proven-unreachable` (requiring an exhaustive geometric proof) from `inconclusive` (warning + proceed for `verifyClickable`, fail unless `allowInconclusive: true` for explicit `spatial-clickable`) keeps headless clickability mathematically sound.
- **Allow `run-stage-activity` to target bare `Composition`s or diegetic `Render Surface`s in Phase 4:** Rejected because bare `Composition`s lack independent Stage outputs/cameras and `Render Surface` outputs cannot directly admit screen input without a UV-mapped mesh input-forwarding consumer.
- **Allow `spawn_composition` to recursively instantiate and activate nested `Controller`s:** Rejected because nested transient controllers multiply execution budgets and introduce presentation-only `Composition Signal`s lacking authoritative `RuntimeSession` keys for Replay.
- **Fold planar walkable-region / 2D-XZ collision helpers into Phase 4:** Deferred cleanly so Phase 4 stays focused on `Stage Controller`, `Stage Activity`, `DesiredMountedStage`, and spatial clickability testing.

## Consequences

- Modal `Stage Activity` outcomes, headless `stage-activity-outcome` mocks, Replay, and Rollback stay bit-consistent by construction, while ambient and Session-mounted `Stage Controller`s retain full live gameplay query and command authority with atomic fault-safe batching and deduplicated Replay.
- Every Phase 4 schema extension (`Controller` attachment, `DesiredMountedStage`, `run-stage-activity` / `mount-stage` / `unmount-stage`, `save-file` V1 `desiredMountedStages`, and test-record `stage-activity-outcome` / `spatial-clickable`) lands atomically in its owning ticket under `SCHEMA_VERSION_POLICY.md` across C++, TypeScript, and `contracts.tsv`, with both C++ and TypeScript `compiled_project_save_contract()` projections keeping unchanged projects' `sc2:` hashes identical.
- `FocusedPreviewPresenter` separates passive **Neutral** state (Edit mode, timeline scrubbing, `noveltea render`) from **Live Play** and **Live Paused** controller states, tracing emitted signals and activity outcomes locally without touching live gameplay state.
