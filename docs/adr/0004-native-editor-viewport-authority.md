# Make native FocusedPreviewPresenter with an opt-in C++ edit overlay the sole Stage rendering authority

Status: accepted (Phase 1 spatial foundation; 2026-12-02, #664; native Room Edit cutover specified for Phase 2).
Amended: 2026-12-03 (#669 — ordered local speculative overlay queue, FIFO command chaining, lifecycle flush barriers, and certified incremental transform preview deltas; Phase 2 grilling — Room Edit WebGL2 Adapter retirement, shared marquee/2D resize on `ViewportEditOverlay`, and scrubbable `CompositionEditor`; #688 — first-party editor-only 3D mesh gizmos, depth-aware selection outlines gated by an Electron WebGL2 feasibility witness, 8-handle Canvas2D manipulation with atomic visual-preserving pivot edit, coalesced hover forwarding, and updated Edit-only controls).

Amended: 2026-12-06 (#684 — accept native Room cutover without comprehensive legacy viewport parity; defer Room–Stage authoring and lifetime design until a separate grilling session, before the public StageController contract. Runtime correctness and record ownership remain mandatory).

## Decision

Stop expanding `AUTHORING_WEBGL_RENDERER` (the Electron renderer's browser-side TypeScript/WebGL2
mirror of `WorldPresentationBackend`) for Rooms or spatial Stages. Make the native/WASM
`FocusedPreviewPresenter` — generalized from `Room` to `Stage` — the single authoritative
presentation renderer for both Editor Edit and Preview.

To provide responsive direct manipulation without React↔iframe `MessageChannel` drag lag, compile
an optional in-canvas **`ViewportEditOverlay`** behind a new CMake flag
**`NOVELTEA_ENABLE_EDITOR_VIEWPORT`** (enabled for `apps/editor_preview` and optional devtools
sandbox builds, strictly `OFF` in release `noveltea-player` builds). The overlay renders workspace
cameras (2D pan/zoom, 3D orbit/fly), selection outlines, and 2D/3D transform gizmos in the same
bgfx frame as `FocusedPreviewPresenter`, tracks drag gestures locally inside WASM at native frame
rate, streams throttled readout updates to the React Inspector, and commits one semantic command
over `MessageChannel` into the Editor's authoritative `CommandBus` on pointer release.

In Electron, document-level input owns the pointer gesture without explicit pointer capture,
forwarding lease/configuration-scoped normalized samples to WASM over the existing port.
Native WASM remains the sole spatial evaluation and gizmo drawing authority; the input
surface does not reconstruct presentation geometry. The Phase 1 handoff retains the
released sample until publication and can buffer one following gesture. Under #669,
consecutive gestures no longer wait for prior command acknowledgment or full focused-document
replacement: completed drags promote immediately inside WASM into an ordered local speculative
overlay queue while completed transform intents dispatch serially to native authority.

Every viewport drag is strictly a **speculative authoring interaction**, never a direct mutation
of Project source or a second undo stack:

- **Writable target boundary in Phase 1:** Direct nodes belonging to `records/stages/<id>.yaml`
  are directly draggable and write authored local transforms back to that Stage record; nested
  `Composition` children are selectable/inspectable and **read-only** in the Phase 1 viewport
  (instance-level override editing on Composition mounts waits for Phase 2).
- **During pointer drag:** Applies only a local transient visual override inside WASM keyed by
  local drag identity, source record/revision, expected native working revision, and correlation
  ID, while streaming throttled numeric readouts to the React Inspector. World-space manipulation
  must preserve an exact shear-free authored local TRS representation across the entire gesture
  (evaluated per operation and handle and latched to Local fallback or rejected at gesture start):
  world translation requires an invertible `parent_world`; world rotation requires a uniform-scale
  orthogonal/similarity `parent_world` ($P_3^T P_3 = k^2 I, k > 0$, supporting mirrored similarity
  ancestors while preserving signed local scale); uniform center scale is always eligible; and
  world axis/planar scale requires both a similarity `parent_world` and a node world rotation that
  is a signed axis permutation within tolerance. Any other rotate/scale gesture latches Local
  orientation at gesture start rather than decomposing a sheared world matrix.
- **On pointer release:** Emits one authoritative semantic command through the Editor's
  `CommandBus` and native authoring transaction boundary (one atomic Command History / Undo entry,
  participating in Save Units and three-way external-conflict reconciliation). Inside WASM,
  pointer release synchronously promotes the completed effective drag into an ordered local
  speculative overlay entry `(overlayId, nodeAddress, targetTransform)` and unlocks the next
  gesture immediately from the currently displayed state (same node or different nodes). Clicks,
  zero-effect gestures, cancellations, and intermediate motion samples enqueue neither an overlay
  nor a Command History entry.
- **Ordered local-queue chaining vs. external-change rejection (#669):** The renderer mirrors the
  ordered FIFO queue for Inspector readouts and serialized native command dispatch. As each
  queued local viewport command is acknowledged and advances `workingRevision`, the next queued
  viewport command dispatches against that newly acknowledged revision after re-verifying target
  Stage/node writability and confirming that no non-queued, external, structural, or conflicting
  mutation intervened. Any external edit, rejection, structural mutation, Save-discard, or lease
  loss immediately drops remaining dependent queued overlays, clears WASM speculative overlays,
  and restores the authoritative presentation with surfaced diagnostics and zero Command History
  entries for rejected gestures (preserving full protection against concurrent external AI-agent
  YAML edits).
- **On Escape, focus loss, preview remount, or cancellation:** Discards the local transient
  override with zero Command History entry.
- **Lifecycle & shortcut flush barriers (#669):** Extend Electron's `before-input-event` child-frame
  forwarding with Edit-only gating before event consumption so focused Edit viewports route
  `Ctrl+Z`, `Ctrl+Shift+Z` / `Ctrl+Y`, and Edit tool shortcuts straight to the Editor's
  `CommandBus` (never hijacking keyboard input inside live `Play` or interactive `Preview`
  sessions):
  - An **active mid-drag gesture** always cancels synchronously with zero Command History entry
    before `Ctrl+Z`, `Ctrl+S`, tab/Project close, or external conflict resolution.
  - **`Ctrl+S` / Save All / tab & Project close** flushes and awaits all already-released queued
    viewport commits for the owning Save Unit before saving or closing.
  - **`Ctrl+Z` / `Ctrl+Y` (Undo / Redo)** flushes already-released queued viewport commits into
    Command History first, then executes Undo/Redo and clears speculative overlays to the
    authoritative undone/redone state.
- **Certified incremental preview updates (#669):** When a Stage revision transition touches only
  direct Stage Node transforms (whether from viewport drags, Inspector numeric edits, or
  Undo/Redo) with an unchanged native semantic-graph generation, the coordinator dispatches a
  certified `StageTransformDelta` to `FocusedPreviewPresenter` that updates base transforms
  in-place, retires only the acknowledged overlay IDs, and preserves GPU textures/buffers, pooled
  `Render Surface`s, workspace cameras, and newer queued speculative overlays. Any structural,
  Composition, attachment, camera-projection, resource, or revision-continuity mismatch falls
  back automatically to full focused-document replacement.
- **Frozen Room Edit compatibility:** While `AUTHORING_WEBGL_RENDERER`'s Room adapter remains
  frozen through Phase 1, `FocusedPreviewPresenter` acknowledgments preserve the resolved
  visibility metadata (`roomResolution`) consumed by legacy Room Edit until Phase 2 retires it.

Phase 1 introduces `ViewportEditOverlay` for all new spatial/3D Stages while freezing
`AUTHORING_WEBGL_RENDERER`'s Room adapter (zero new features added). Phase 2 completes the cutover:

- **Unified Room / Stage native viewport & Room WebGL2 deletion:** Phase 2 retains native
  Room Edit/Preview, basic usable implicit Canvas editing through the Room CommandBus, and
  explicit ordered Stage stack preview, semantic selection and navigation. Delete the browser
  Room Edit adapter (`RoomEditSurface.tsx`, `room-edit-projection.ts`,
  `room-edit-animation.ts`, `room-edit-presentation.ts`, `room-edit-visibility.ts`,
  `room-edit-selection.ts`, `room-edit-navigation.ts`) and all production `roomResolution`
  preview acknowledgment consumers. Retain browser WebGL2 for shared Material preview swatches,
  `MaterialSelector` thumbnails, and Shader Source previews.
  Comprehensive legacy Room visual/manipulation parity is no longer a Phase 2 gate: do not
  expand the temporary implicit Canvas editor pending the Room–Stage authoring redesign.
  Preserve existing schemas, runtime behavior, revision-fenced atomic Room mutations,
  Save/Undo ownership and Preview input isolation. This does not relax Stage/Composition
  viewport requirements or authorize a second renderer.
- **Per-record Save Unit / Undo ownership across Room, Stage, and Composition editors:**
  - Implicit legacy-Canvas Rooms (`stages` unset) edit Room-owned placements, anchors,
    interactables, props, environments, overlays, and hotspots through Room-owned authoring
    controls; the interim native viewport supports applicable direct geometry edits
    (committing to Room YAML via `CommandBus`).
  - Explicit Stage-mounted Rooms (`stages:` set) preview the complete stacked multi-Stage output in
    the native Room viewport; single-click selects a mounted Stage slot (distinguishing repeated
    Stage mounts by `slotId`, with Room-owned semantic targets taking precedence over Stage slots)
    and double-click or an explicit open action navigates into `StageEditor` or `CompositionEditor`
    rather than mutating external Stage records inline from `RoomEditor`.
  - `CompositionEditor` gains live scrubbable native preview (`FocusedPreviewPresenter` wrapping
    standalone `Composition` records in a deterministic transient preview Stage — defaulting to
    `canvas-2d` with an explicit `world-3d` toggle and space-admission diagnostics — without
    persisting preview-only Stage data into reusable `Composition` YAML), internal node viewport
    editing, and a shared dope-sheet timeline panel (also shared by `StageEditor`). Ordinary
    playhead scrubbing updates `sampleTimeMs` on the resident admitted preview document with zero
    document/resource rebuilds or Command History entries, rejects superseded samples after
    revision or remount, and resumes the live clock when cleared (`null`). In `StageEditor`,
    mounted `Composition` instances allow viewport editing of the mount node and explicitly exposed
    invertible direct `vec2`/`vec3` transform-bound `Composition Contract` inputs while private
    internal nodes remain read-only; standalone `records/motion-tracks/` presets are inspect-only
    inside Stage/Composition timelines with navigation to the owning record for edits.
- **First-party editor-only 2D/3D manipulator & depth-aware selection-outline architecture (#688):**
  - Build the upgraded 2D/3D viewport manipulation and selection-feedback system natively in C++
    behind `NOVELTEA_ENABLE_EDITOR_VIEWPORT` with **zero third-party C++ gizmo dependencies**
    (avoiding drag-ownership conflicts with the `#669` speculative overlay queue, avoiding
    lossy 4×4 matrix decomposition under non-uniform or rotated transforms, and keeping WebGL2 free
    of geometry shaders).
  - Separate manipulator/interaction state from GPU submission: `apps/editor_preview` (and its
    Catch2-testable overlay library linked into `noveltea_presentation_tests`) owns gizmo geometry
    generation, analytic ray/screen hit-testing, hover state, snapping, and gesture math;
    `noveltea_engine`'s `Renderer` exposes a narrow `NOVELTEA_ENABLE_EDITOR_VIEWPORT`-gated
    overlay seam owning bgfx views, on-demand pooled `Render Surface` targets (zero surfaces
    allocated in Preview or release players), and a separate editor-only shader manifest gated
    across shader compilation, build-cache materialization, staging, and export so release
    `noveltea-player` binaries and packaged runtime assets contain zero editor-overlay symbols
    and zero editor-only shaders.
  - Render **World3D** selection feedback with per-output depth awareness distinguishing visible,
    occluded, read-only `Composition` descendant, and hovered occurrences—validating per-output
    depth provenance, retained visible + occluded coverage, stacked World output order, and alpha
    cutouts in packaged Electron WebGL2 (`web-editor-preview`) before fixing the exact outline
    pass count (since standard runtime World depth attachments are write-only). Bound mask
    resource usage against the shared [Render Surface pool](../rendering/RENDERER.md#surfaces-and-views)
    (24 slots when this decision was made) with a deterministic fallback on exhaustion.
    Pair outlines with 3D helper wireframes for non-renderables (`Camera` frusta, empty
    groups, `Input Region` attachments), a toggleable depth-write-free `XZ` reference grid, and
    depth-cleared 3D indexed-mesh gizmos with constant apparent screen size, grazing-angle
    fade/disable, and depth-aligned handle hit resolution.
  - Render **Canvas2D** manipulation natively as a dedicated 2D system (8-handle corner/mid-edge
    bounds resize on eligible bounded nodes with `Shift` aspect lock and `Alt` center-symmetric
    resize, exterior rotation zones, axis constraints, and visual-preserving `Pivot Edit`
    committing paired `{ position, pivot }` as one canonical atomic gesture through preview
    samples, `StageTransformDelta`, speculative rebase, and one `CommandBus` entry).
  - Keep `StageViewportEditConfig.space` strictly as the Stage coordinate-space discriminator
    (`'canvas-2d' | 'world-3d'`) and introduce a distinct `orientation: 'local' | 'world'` field.
    Coalesce normalized pointer hover `[x, y]` to latest-only animation-frame delivery over the
    existing iframe `MessageChannel` directly to WASM (zero Electron main-process IPC, discarding
    stale replies on pointer leave, drag takeover, lease/config change, or Preview transition).
    Default `StageEditor` to **Edit** mode while defining **Preview** by observable behavior
    (hide overlays, restore authored camera, restore interactive input), adopt Edit-only controls
    (`Q` Select combined Move+Rotate, `W` Move, `E` Rotate, `R` Scale, `T` Local/World orientation
    with operation-specific Local latching, `V` Pivot Edit, `F` Frame selection, right-mouse-held
    `WASD`/`QE` Fly; removing `G` and reassigning `R`/`T`), preserve `#669` acknowledgement-independent
    gesture start and p95 latency gates (`<5 ms` delta apply, `<1 ms` gesture sampling) with
    overlays and hover active, and render the live numeric drag badge in React over
    `StageViewportInputSurface` from the existing throttled drag readout stream.

## Accepted refinement after physical-display testing (#696–#698, 2026-12-04)

Status: accepted design, pending implementation and renewed #695 certification.

- **Native viewport authority includes the built-in Settings demonstration.** Reuse the same
  WASM/bgfx preview host, focused document realization, input path, overlay renderer, picker
  and gesture math for an application-owned demonstration scene as for Project viewports.
  A separately admitted built-in preview source uses the existing loopback and typed transport
  without a fake Project session, without changing Project asset authority, and without taking
  another viewport's lease. Its completed gestures update a temporary local document/revision,
  not CommandBus or Project history. This accepts the cost of a lazily instantiated native
  preview rather than maintain a second TypeScript rendering/interaction implementation
  that would drift from the real editor. Suspend hidden hosts and release the demonstration
  host on category exit; extend shared infrastructure narrowly, not a general demo framework.
- **Authored geometry, visible handle geometry, and interaction geometry have distinct
  responsibilities.** Native gizmo picking admits deliberate, generous handle regions instead
  of requiring visible triangle intersection for every hit. Preserve direct visible-hit
  precedence, deterministic proximity/depth ordering and grazing/representability protections;
  shafts are guides, not acquisition targets. Positive effective-coordinate axes no longer
  flip toward the camera. Hover and gesture admission use the same picker and an optional
  demonstration-only diagnostic shows its real hit regions. The Q tool is named Transform
  and combines Move and Rotate, including interactive view-axis roll. These decisions
  supersede the original #688/#692 flip and exact-mesh-only acquisition requirements.
- **Selection bounds complement silhouettes rather than replace them.** Preserve depth-aware
  silhouettes and their state/ownership distinctions; offer user-selectable oriented
  bounds (including subdued hidden edges and aggregate selected hierarchy-root bounds) or
  both, with no change to authored geometry or scene picking. This revises #688's
  bounds-as-fallback-only decision based on display ergonomics.
- **Viewport preferences are application-owned, not authored Project data.** React owns
  preference persistence and settings controls; native owns presentation and picking.
  Update style without document replacement, resource staging or per-sample main IPC;
  admitted gestures retain their frozen interaction basis. Share the same preferences
  between the built-in preview and real Stage/Composition/future Room consumers. Keep
  diagnostic hit-region display transient and preview-local. Exact defaults, ranges and
  testable interaction contracts live in #696–#698; current behavior documentation is
  updated on implementation.
- At the #695 gate, group rotation and scale were deferred to #699. The latter
  extends World3D multi-selection with one shared centroid and exact-TRS
  Rotate/Scale admission (see the current preview communication contract).
  No new runtime/player capabilities or schema changes to authored content.
  #695 must be recertified after #696–#698 and maintainer Linux + WSLg sign-off before #684.

## Considered Options

- **Continue extending `AUTHORING_WEBGL_RENDERER` in TypeScript/WebGL2:** Rejected because
  reimplementing hierarchical `Stage Node`s, `Perspective3D` cameras, depth testing, pooled
  `Render Surface` flattening, `MotionTrack`s, and future 3D/particle Feature Modules in browser
  TypeScript would create a permanent second presentation engine prone to visual drift.
- **Render selection outlines and drag gizmos in React/DOM over the WASM preview iframe:**
  Rejected because routing pointer drag events asynchronously across the `MessageChannel` boundary
  introduces visible 1–3 frame desync between gizmos and rendered content.
- **Adopt a third-party immediate-mode C++ gizmo library (`Im3d`, `ImGuizmo`, or `tinygizmo`):**
  Rejected after inspecting upstream sources (`#688`) because they own frame-local active drag
  state that conflicts with `#669`'s speculative overlay queue, rely on 4×4 matrix decomposition
  or lack sheared-ancestor protection, lack Canvas2D manipulation and combined Select gizmos, or
  require geometry shaders / Dear ImGui that are unsuitable for WebGL2 `apps/editor_preview`.
  Proven grazing-angle, procedural-mesh, and bgfx outline techniques from `Im3d`, `tinygizmo`,
  and `UnravelEngine` remain implementation references rather than runtime dependencies.

## Consequences

- Editor visual parity matches player rendering by construction across 2D, 2.5D, and 3D Stages,
  and all Feature Modules automatically work in Editor Edit/Preview without a second TS backend.
- `apps/editor_preview` carries a clean, compile-gated edit-interaction layer (`ViewportEditOverlay`)
  that never ships in player binaries, while React retains workbench chrome (Layers tree,
  Inspector, toolbars, context menus, undo/redo, and native persistence).

<!-- not-in-repo: RoomEditSurface.tsx -->
<!-- not-in-repo: room-edit-projection.ts -->
<!-- not-in-repo: room-edit-animation.ts -->
<!-- not-in-repo: room-edit-presentation.ts -->
<!-- not-in-repo: room-edit-visibility.ts -->
<!-- not-in-repo: room-edit-selection.ts -->
<!-- not-in-repo: room-edit-navigation.ts -->
