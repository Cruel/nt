# Room–Stage Ownership, Continuous Stage Lifetimes, Unified Spatial Interaction, and Transition Materials

Status: accepted (2026-12-09; #736 / #727). See the [certification ledger](../architecture/certifications/room-stage-certification.md) for tested revisions and explicit exclusions. Phase 4 `StageController` is unblocked.

## Decision

Establish seven durable architectural boundaries separating semantic Room contexts from spatial
Stage presentation while preserving zero-friction traditional 2D VN authoring and NovelTea's
single-current-version schema policy (`SCHEMA_VERSION_POLICY.md`):

1. **Unified Stage-only presentation with an Inline Stage shortcut (single atomic cutover):**
   - Every Room renders exclusively through an ordered `stages:` stack containing inline Room-owned
     Stages (embedded directly inside the Room's own `records/rooms/<id>.yaml` with a compact VN
     shorthand so single-Room 2D VNs require no separate `records/stages/<id>.yaml` file),
     referenced standalone `Stage` records, or a mix of both.
   - Legacy parallel Room spatial fields (`background`, `props`, `environments`, `placements`,
     `anchors`, `presentation_space`, standalone `hotspots`), parallel Hotspot definitions, and
     the Room `compose` hook name (`compose` → `resolve`) retire in **one single atomic cutover**
     (`#735`) under `SCHEMA_VERSION_POLICY.md` with zero dual-schema window and fail-closed
     rejection of legacy-only and mixed-shape Room records. Earlier milestone tickets remain
     strictly additive/preparatory against the existing canonical V1 Room shape.
   - `RoomEditor` owns Room semantics, ordered Stage stack management, Room-level target bindings,
     direct native `ViewportEditOverlay` editing for Inline Stages, and navigation into
     `StageEditor` / `CompositionEditor` for standalone Stages—retiring `#684`'s deferred
     legacy-only Room Edit parity backlog. One-click **"Extract to Standalone Stage"** is a
     classified multi-owner structural command in `STRUCTURAL_AUTO_COMMIT_RULES` using the shared
     workspace transaction writer (`PROJECT_STRUCTURAL_COMMAND_PERSISTENCE.md`).

2. **Stage-declared continuity (`room-local | continuous`) and normalized `ContinuousStagePresentationOwner`:**
   - Rooms stay flat with no mandatory `Area` container record. Continuity is declared once on each
     standalone `Stage` record (`continuity: room-local | continuous`, defaulting to `room-local`);
     inline Room Stages are always `room-local`.
   - `room-local` mounts remain owned by `CurrentRoomPresentationOwner { visit, room }` keyed by
     `{ CurrentRoomPresentationOwner, StageMountSlotId }` and allocate a fresh `StageOccurrenceId`
     on every Room entry (preserving the classic VN "Room change = fresh slate" mental model).
   - `continuous` mounts are strictly **1:1 with `StageId`** in v1 (no per-mount `isolated` or
     `group` overrides) and normalize to one durable `StageMountKey`:
     `{ ContinuousStagePresentationOwner { StageId }, canonical_slot ("continuous") }`—completely
     independent of `stages:` list order and Room-local mount aliases. Duplicate mounts of the same
     continuous `StageId` within one Room fail validation. Room-local signal/cue/region bindings
     translate in the Room layer rather than altering the Stage's durable mount key.
   - On Room transitions `A -> B`, stack reconciliation extends `StageOccurrences` to retain any
     continuous mount whose normalized `StageMountKey` is required by both `A` and `B` (preserving
     live `StageOccurrenceId`, GPU `AssetLease`s, ambient motion, and future Phase 4
     `StageController` handles, reordering compositing order without remounting), unmounts
     continuous mounts omitted by `B` (not an unbounded cache), and replaces `room-local` mounts
     cleanly. Same-Room re-entry resets `room-local` mounts while retaining `continuous` mounts
     unless the transition explicitly sets `resetContinuous: true`.
   - When a continuous Stage unmounts, its `ContinuousStagePresentationOwner` desired presentation
     overrides are cleared cleanly; durable world state belongs in `SessionState` Properties and
     Interactables and re-derives via Stage `resolve` hooks if mounted again later. Load and
     Rollback reconstruct continuous Stages from authoritative `Desired Presentation State` with a
     fresh `StageOccurrenceId` without serializing GPU handles, ambient phase, or controller VM
     state. `Session`-owned Stages remain independent of Room stacks.
   - Each Room mount declares its camera handoff policy: either a named `Camera` node on the Stage
     or `inherit` (preserving live camera pose across transitions for continuous 3D navigation;
     on first entry without a retained prior pose or on save restore without a saved desired
     camera pose, `inherit` falls back deterministically to the Stage's primary authored Camera).
     The literal `inherit` is reserved and cannot be used as a Camera node ID; non-Camera
     nodes may still use it.

3. **Room-agnostic Stages, Stage-wide visual presence, three-state `Reachability`, and decoupled Character presence:**
   - Stages never store `RoomId`s; they expose named Cameras, Anchors/Slots, `Drop Surface`s, and
     neutral `Input Region` declarations (edited in `StageEditor`). Each Room claims its own Slots,
     ordered `Drop Surface`s, and `Input Region` semantic target bindings inside the Room record.
   - Mounting a continuous Stage projects Interactable Instances located in *any* Room bound to
     that continuous mount key so objects across an open shared set remain physically visible,
     while only the `Current Room`'s three-state **`Reachability`** policy (`full`, `distant`, or
     `visual-only`) governs Exploration interactivity—enforced both during `Verb Offer` discovery
     and at final Exploration command admission across **all** bound Verb slots (including
     secondary slots), while keeping explicit scripted/Lua/Scene commands under scripted authority:
     - Entities located in `Current Room` and regions bound directly by `Current Room` default to
       `full`; entities in sibling Rooms on the same continuous Stage default to `visual-only`
       unless explicitly admitted as `full` or `distant`.
     - `distant` rules support either **Verb-filtered** interaction (admitting only explicitly
       allowed Verbs such as `examine`) or **approach-via-Exit** (clicking triggers a declared
       `Current Room` `Exit` through canonical `FlowExecutor` lifecycle and guards).
   - Shared stateful scenery visible across multiple Rooms (e.g., a central fireplace or hallway
     door) is modeled as an **Interactable Instance** placed on the shared Stage rather than
     introducing multi-owner "Stage Features." Room-owned `Feature`s remain strictly single-Room.
   - **Location split:** Interactable Instances preserve strict single authoritative `Location`
     (Room, Inventory, or Unplaced) to uphold stack split/merge and Inventory containment
     invariants. Characters retain optional tracked `Location` for schedule/map logic, while
     declarative conditional Room/Stage cast appearances no longer require
     `character.location == current_room`.

4. **Atomic candidate admission, layered pure presentation resolution (`Stage` → `Room`), and strict `Scene Stage` isolation:**
   - Pre-commit navigation (`beforeLeave` / `beforeEnter`, candidate Stage/Room resolution, and
     `MandatoryAssetGate` admission) commits atomically for **all** navigation modes—including
     `Cut` (which still gates on mandatory asset readiness before committing the Room or running
     `afterLeave`/`afterEnter`, while allocating zero timed transition surfaces). Any pre-commit
     or asset-admission failure rolls back pre-commit writes cleanly and leaves the source Room's
     live stack, continuous occurrences, leases, and Exploration bindings intact.
   - Every resolution builds on a fresh draft: pure, deterministic, read-only-gameplay Lua
     `resolve` hooks run on mounted `Stage`s first (set-wide visual state) and then on the `Room`
     (renaming legacy Room `compose` → `resolve` atomically at cutover), merging below explicit
     `Desired Presentation State` overrides and Scene overlays without disturbing retained
     `StageOccurrenceId` lifetimes.
   - `Scene Stage` policies preserve strict authority boundaries: `inherited` operates atop the
     live `Current Room` Stage stack with invocation-qualified `ScenePresentationOwner` overrides
     cleaned up on Scene exit; `staged-room` mounts the referenced Room's Stage stack strictly
     under `ScenePresentationOwner` as isolated occurrences (never adopting
     `ContinuousStagePresentationOwner`, never mutating, hijacking, or unmounting the `Current
     Room`'s live continuous Stages, and never admitting Exploration or running Room lifecycle);
     `blank` mounts a clean `ScenePresentationOwner` Stage.

5. **Unified `RoomNavigationTransitionOperation` with `Transition Material`, `CameraBlend`, and `CameraTrack`:**
   - Extend `RoomNavigationTransitionOperation` (`CausalBarrier`, honoring `skippable`, `clock`,
     and `PresentationFlowCompletion`) with four first-class modes while preserving existing
     single-surface `Fade` cost:
     1. **`Cut`:** Synchronous after mandatory-asset admission, zero transition surfaces.
     2. **Whole-stack `Fade` (single-surface phase swap) / `Dissolve` (dual live surfaces) / `Transition Material` (`ShaderRole::Transition`, dual live surfaces):**
        `ShaderRole::Transition` reserves renderer-owned premultiplied samplers `s_source`
        (stage 0, clamp/linear) and `s_target` (stage 1, clamp/linear), standard `u_progress`
        (`float` in `[0, 1]`) plus timing/resolution semantics, optional author-bound textures
        (such as grayscale rule masks), and premultiplied-alpha replacement output. Outgoing and
        incoming revisions render live every frame via `StageTransitionBackend` revision retention
        while `Current Room` and gameplay input sit on the committed revision; accepted `Skip`
        completes cleanly and clears the barrier, while cancellation remains a distinct typed
        result.
     3. **Retained-Stage `CameraBlend`:** Keeps retained continuous Stage(s) live on screen without
        dual-surface double-rendering, smoothly interpolating (linear position, shortest-path
        quaternion SLERP, compatible projection zoom/FOV) from the outgoing live Camera pose to the
        destination Room's Camera over `duration` + `easing`, while swapped `room-local` layers
        settle at logical commit.
     4. **Retained-Stage `CameraTrack`:** Evaluates a pure authored `Motion Track` targeting the
        retained Stage's Camera node across `[0, duration]` (taking precedence over ordinary Camera
        ambient tracks during the transition), settling cleanly to the destination Camera on
        completion or `Skip` (and diagnosing cleanly with deterministic fallback if invoked when no
        compatible shared Stage is retained).

6. **Consolidated 2D/3D `Input Region` & `Hotspot` contract with configurable masks and shader highlights:**
   - Unify Room scenic Hotspots and Interactable Presentations onto one shared `Input Region` +
     `Hotspot` contract and one shared `Hotspot Focus` workspace (retiring parallel `RoomHotspot`
     vs. `InteractableHotspots` machinery atomically at cutover).
   - Admitted region shapes in this milestone cover analytic 2D rectangles/polygons (retaining
     Animation motion tracks), `visual-alpha`, per-region mask Image Assets, indexed multi-region
     `Nearest`-sampled mask Image Assets (background value `0` / transparent = no region), and
     `World3D` primitive `Mesh` (`Box`/`Plane`), `InputBox` volumes, and UV-mapped 2D masks on
     textured 3D planes (glTF `.glb` sub-mesh picking remains in the parallel 3D Track).
   - Every 2D region supports a configurable **`hitTolerance`** in logical reference pixels (exact
     hits always outrank tolerance-only hits under deterministic priority/order tie-breaks,
     strictly pre-`Reactive Driver` neutral) decoupled from the exact un-dilated mask passed into
     a configurable **`HotspotOverlay` Material** so shaders drive arbitrary highlight visuals.
   - Scenic Stage Visual regions bind via the active Room to `Exit`, `Interactable Instance`,
     `Room Feature`, `Composition Signal`, or inert `none`; Interactable Presentations bind
     regions to `self` or owner-local `Feature`s identically across 2D sprites and 3D primitives.

7. **Unified `Drop Surface` attachment with deterministic committed placement:**
   - Add a `Drop Surface` attachment on `Stage Node` supporting:
     - `Canvas2D`: valid drop region (mask Image Asset or normalized shape) plus an optional 2D
       depth/scale mask (`0..1` luminance interpolating resting scale between `[minScale, maxScale]`
       and optional `painterOrder` / `zpos` band).
     - `World3D`: a 3D surface plane (with optional 2D UV drop mask projecting valid `(u, v)` to
       resting 3D position + surface normal) or a curated Drop Slot pool (ordered Stage Anchors
       with optional radius jitter).
   - Rooms declare an ordered list of claimed `Drop Surface`s on their mounted Stage(s). Drop
     execution extends the existing atomic world move to sample deterministically (accepting
     random-valid-point or explicit target point/slot for future Inventory drag-and-drop),
     evaluates the sampled point through the `Drop Surface` node's transform into **Stage-root
     coordinate space** (`Canvas2D` reference units or `World3D` meters), and commits that
     self-contained Stage-root transform (`room`, normalized `StageMountKey`, Stage-root
     `position` / `rotation` / `scale`, and `painterOrder` / `zpos`) into `SessionState`'s
     upgraded dynamic Interactable occurrence (`DynamicRoomOccurrence`, never parented dynamically
     to the `Drop Surface` node). Failed drops preserve Inventory, Location, placement, and RNG;
     admitted saves restore committed Stage-root transforms directly without mask resampling
     (while mask recompilation updates the compiled `Save Contract` per
     `SCHEMA_VERSION_POLICY.md`).

## Considered Options

- **Introduce a first-class `Area` / `Space` container record:** Rejected to avoid locking Rooms
  into a rigid single-parent hierarchy when overlapping Stage stacks are useful, and because
  declaring `continuity: continuous` directly on `Stage` gives equally low YAML boilerplate with
  one fewer domain record type.
- **Require explicit `instanceKey` strings or per-mount `isolated`/`group` overrides in v1:**
  Rejected because repeating string keys across participating Rooms adds boilerplate and typo risk,
  and rare dual-copy overrides complicate mount identity, sibling projection, and saved keys
  without a concrete v1 author scenario. Normalizing continuous mounts strictly 1:1 with `StageId`
  keeps identity clean; a `group` qualifier can be added later if needed.
- **Run a temporary dual-schema Expand–Contract window (legacy Room fields + Inline Stages accepted simultaneously):**
  Rejected because `SCHEMA_VERSION_POLICY.md` requires a single canonical V1 shape at each
  boundary; earlier tickets stay additive/preparatory against the existing V1 shape, and the public
  Room/Hotspot/`resolve` replacement + `feature-lab` migration + legacy deletion land in one atomic
  cutover (`#735`).
- **Keep Room's legacy `compose` hook name alongside Stage's `resolve` hook:** Rejected to avoid
  carrying two inconsistent names for pure resolution hooks after `CONTEXT.md` already standardized
  on **Room Resolution**; renaming Room `compose` → `resolve` atomically in `#735` aligns both.
- **Make `Fade` dual-surface alongside `Dissolve` and `Transition Material`:** Rejected to preserve
  `Fade`'s existing single-surface allocation and frame-cost budget (`native_scene_target_count = 1`);
  only `Dissolve` and `ShaderRole::Transition` allocate dual live surfaces.
- **Include `.glb` sub-mesh picking inside `#727`:** Rejected because `.glb` model import belongs
  to the parallel 3D Track; scoping `#729` to existing `Box`/`Plane` primitives, `InputBox`
  volumes, and UV-mapped 2D masks avoids introducing an unbuilt dependency while keeping the
  `Input Region` seam ready for glTF sub-meshes later.
- **Eliminate `Room Feature` in favor of inline Room-scoped Interactables:** Rejected to avoid
  unnecessary semantic churn across Verbs, Interactions, and `feature-lab` once the visual, mask,
  Hotspot, and `Hotspot Focus` layers are unified.
- **Persist `ContinuousStagePresentationOwner` overrides across unmount indefinitely:** Rejected to
  keep saves bounded and avoid stale presentation drift; durable state belongs in gameplay
  Properties/Interactables plus Stage `resolve`.
- **Defer `Transition Material` out of this refactor:** Rejected because Room–Stage transitions are
  already being redesigned here and `StageTransitionBackend` already provides live dual-surface
  revision retention.

## Consequences

- Earlier tickets (`#728`–`#734`) land strictly additive/preparatory contracts without creating a
  dual-schema V1 Room boundary; `#735` performs the single atomic cutover of `RoomDefinition`,
  Room `compose` → `resolve`, unified `Input Region` / `Hotspot` authoring contracts, `RoomEditor`,
  `tests/projects/feature-lab`, `contracts.tsv`, and negative legacy-shape rejection tests under
  `SCHEMA_VERSION_POLICY.md` (landing after `#725` Phase 3 certification and before Phase 4).
- `#684`'s deferred legacy-only Room Edit parity backlog is retired cleanly onto unified native
  `ViewportEditOverlay` editing for Inline Room Stages, while `Extract to Standalone Stage` uses
  the classified structural multi-owner transaction path (`STRUCTURAL_AUTO_COMMIT_RULES`).
- The contracts remain seam-ready for later phases without expanding this refactor's scope:
  Phase 4 `StageController` attaches cleanly to retained continuous Stages and `camera: inherit`,
  3D Track adds `.glb` sub-mesh picking and 3D `AudioSource` onto `Stage Node`s, Inventory
  drag-and-drop raycasts directly against `Drop Surface`s, and future `BlendMode` / `AlphaMask` /
  `ColorMatrix` / walkable-mask collision helpers add cleanly onto `Stage Node`.
