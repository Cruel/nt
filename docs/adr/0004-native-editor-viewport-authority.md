# Make native FocusedPreviewPresenter with an opt-in C++ edit overlay the sole Stage rendering authority

Status: proposed (Phase 1 spatial foundation; full Room Edit cutover completed in Phase 2).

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

Every viewport drag is strictly a **speculative authoring interaction**, never a direct mutation
of Project source or a second undo stack:

- **During pointer drag:** Applies only a local transient visual override inside WASM.
- **On pointer release:** Emits one authoritative semantic command through the Editor's
  `CommandBus` and native authoring transaction boundary (one atomic Command History / Undo entry,
  participating in Save Units and three-way external-conflict reconciliation).
- **On Escape / cancellation:** Discards the local transient override with zero Command History
  entry.
- **On concurrent source change or commit failure:** Rejects or reconciles against the exact
  source revision and restores authoritative presentation cleanly (protecting concurrent external
  AI-agent YAML edits).
- **Undo/Redo & shortcut focus routing:** Extend Electron's iframe shortcut forwarding so focused
  Edit viewports route `Ctrl+Z`, `Ctrl+Shift+Z` / `Ctrl+Y`, and Edit tool shortcuts straight to
  the Editor's `CommandBus` (without racing an in-flight drag or hijacking keyboard input inside
  live `Play` / interactive `Preview` sessions), pushing the undone/redone Stage revision right
  back to `FocusedPreviewPresenter`.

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
