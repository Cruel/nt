# Make native FocusedPreviewPresenter with an opt-in C++ edit overlay the sole Stage rendering authority

Status: accepted (Phase 1 spatial foundation; 2026-12-02, #664; full Room Edit cutover remains Phase 2).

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
released sample until publication and can buffer one following gesture. #669 tracks
removing the remaining acknowledgment-dependent delay; acceptance does not claim
that consecutive drags are latency-free.

Every viewport drag is strictly a **speculative authoring interaction**, never a direct mutation
of Project source or a second undo stack:

- **Writable target boundary in Phase 1:** Direct nodes belonging to `records/stages/<id>.yaml`
  are directly draggable and write authored local transforms back to that Stage record; nested
  `Composition` children are selectable/inspectable and **read-only** in the Phase 1 viewport
  (instance-level override editing on Composition mounts waits for Phase 2).
- **During pointer drag:** Applies only a local transient visual override inside WASM keyed by
  local drag identity, source record/revision, expected native working revision, and correlation
  ID, while streaming throttled numeric readouts to the React Inspector. Rotation and scale
  gizmos operate in local space (or restrict world-space rotation/scale strictly to uniform-scale
  ancestors where exact shear-free local representation exists; world translation requires an
  invertible parent transform).
- **On pointer release:** Emits one authoritative semantic command through the Editor's
  `CommandBus` and native authoring transaction boundary (one atomic Command History / Undo entry,
  participating in Save Units and three-way external-conflict reconciliation).
- **On Escape, focus loss, preview remount, or cancellation:** Discards the local transient
  override with zero Command History entry.
- **On concurrent source change or commit failure:** Rejects or reconciles against the exact
  source revision / expected working revision using one deterministic rule: **reject the stale
  drag, restore the current authoritative presentation, and add zero Command History entries**
  (protecting concurrent external AI-agent YAML edits).
- **Undo/Redo & Edit-only shortcut gating:** Extend Electron's `before-input-event` child-frame
  forwarding with Edit-only gating before event consumption so focused Edit viewports route
  `Ctrl+Z`, `Ctrl+Shift+Z` / `Ctrl+Y`, and Edit tool shortcuts straight to the Editor's
  `CommandBus` (**canceling any active drag cleanly before executing Undo on prior committed
  history**, never hijacking keyboard input inside live `Play` or interactive `Preview` sessions),
  pushing the undone/redone Stage revision right back to `FocusedPreviewPresenter`.
- **Frozen Room Edit compatibility:** While `AUTHORING_WEBGL_RENDERER`'s Room adapter remains
  frozen through Phase 1, `FocusedPreviewPresenter` acknowledgments preserve the resolved
  visibility metadata (`roomResolution`) consumed by legacy Room Edit until Phase 2 retires it.

Phase 1 introduces `ViewportEditOverlay` for all new spatial/3D Stages while freezing
`AUTHORING_WEBGL_RENDERER`'s Room adapter (zero new features added). Phase 2 ports the remaining
legacy flat-2D Room placement/marquee editing gestures onto `ViewportEditOverlay` and retires the
Room WebGL2 presentation mirror (keeping lightweight WebGL2 only for Material swatches if still
warranted).

## Considered Options

- **Continue extending `AUTHORING_WEBGL_RENDERER` in TypeScript/WebGL2:** Rejected because
  reimplementing hierarchical `Stage Node`s, `Perspective3D` cameras, depth testing, pooled
  `Render Surface` flattening, `MotionTrack`s, and future 3D/particle Feature Modules in browser
  TypeScript would create a permanent second presentation engine prone to visual drift.
- **Render selection outlines and drag gizmos in React/DOM over the WASM preview iframe:**
  Rejected because routing pointer drag events asynchronously across the `MessageChannel` boundary
  introduces visible 1–3 frame desync between gizmos and rendered content.

## Consequences

- Editor visual parity matches player rendering by construction across 2D, 2.5D, and 3D Stages,
  and all Feature Modules automatically work in Editor Edit/Preview without a second TS backend.
- `apps/editor_preview` carries a clean, compile-gated edit-interaction layer (`ViewportEditOverlay`)
  that never ships in player binaries, while React retains workbench chrome (Layers tree,
  Inspector, toolbars, context menus, undo/redo, and native persistence).
