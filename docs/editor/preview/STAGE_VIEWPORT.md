# Stage Viewport

<!-- not-in-repo: scripts/certify-stage-transform-delta.cjs -->

How the editor selects, moves and frames things in a Stage, Composition or inline Room Stage. The engine draws
the handles and works out what the pointer hit. The editor turns a finished gesture into one undoable edit.

Preparing and publishing the picture is covered in [Focused previews](FOCUSED_PREVIEWS.md). Keys are listed in
[Hotkeys](../HOTKEYS.md).

## Files

| File | Role |
| --- | --- |
| `editor/src/renderer/editors/stages/StageEditor.tsx` | Tool, selection and commands; `CompositionEditor.tsx` is the equivalent |
| `editor/src/renderer/preview/StageViewportInputSurface.tsx` | Catches the pointer and keys above the iframe |
| `editor/src/renderer/preview/stage-viewport-transaction.ts` | Queue from released gestures to commands |
| `editor/src/renderer/preview/stage-transform-delta.ts` | Fast update for transform-only edits |
| `editor/src/renderer/preview/use-stage-transient-scrub.ts` | Live changes while dragging an Inspector value |
| `editor/src/renderer/editors/stages/inspector/live-fields.ts` | Connects one Inspector value to live preview, cancel and save |
| `apps/editor_preview/viewport_edit_bridge.cpp` | C functions, camera, selection and ownership of the edit session |
| `apps/editor_preview/viewport_edit_overlay.cpp` | Picking, gestures, snapping and outlines |
| `apps/editor_preview/viewport_gizmo_2d.cpp`, `viewport_gizmo_3d.cpp` | Handles for Canvas and World |
| `apps/editor_preview/viewport_camera_preview.hpp` | The small camera picture in the corner |

`NOVELTEA_ENABLE_EDITOR_VIEWPORT` compiles this into the editor preview only. Players contain none of it. Its
shaders are listed in `cmake/NovelTeaEditorShaderManifest.cmake` and must not be added to the runtime list.

## A gesture

1. The input surface sends normalized pointer positions over the MessageChannel. The editor page owns the
   mouse, not the iframe, because Chromium can lose movement in an iframe under WSLg.
2. The engine picks a handle or node and reports the start of the drag. It changes only temporary transforms.
   The authored Stage and gameplay picking stay as they were.
3. On release, the engine keeps the new pose on screen and the editor queues one command. The next gesture can
   start at once and builds on that pose.
4. Commands run in order through the CommandBus. Each checks that the Project is still at the revision it
   expects.
5. The new document or delta names the released gestures it includes, and only those are removed from the
   screen.

Rules for this flow:

- Only a release may change the Project. A click without movement only selects.
- Escape, lost focus or a cancelled pointer drops the current gesture, not earlier releases.
- A rejected command, or an edit from elsewhere, drops everything queued after it.
- Save and close wait for released gestures. Undo and Redo also clear what is still temporary.
- Remove temporary poses by their exact IDs. Never assume that a newer document contains them all.

### Fast updates

Three messages update the picture without a full document. If any of their conditions fail, send the whole
document.

- `apply-stage-transform-delta`: only transforms of the Stage's own nodes changed, and the native dependency
  graph proves nothing else did. It names the exact previous revision.
- `apply-stage-transient-patch`: a temporary value while an Inspector control is dragged. It never changes the
  committed document, and `clear-stage-transient-patch` restores it. It cannot load new assets, and it is not a
  way to change gameplay.
- `set-focused-preview-sample-time`: moves the playhead.

To make an Inspector control live, spread `liveFields(...).field(key, fallback)` into it. That covers the value,
preview, cancel, rejection and one undo step per drag. Use `liveMember` for one number of a rectangle, vector or
pair. `LiveSlider`, `ScrubNumberField` and `VecField` accept it directly. Keep gesture code in the control, and
conversion between authored and compiled data in the section that needs it. `StageLightInspector.tsx` is the
example. The Transform, Compositing, Deformation and Model sections still connect their fields by hand.

### Where a value comes from

`StageParameterControl.tsx` adds the source menu to a field. Every field that a binding can address has one.
Pass `parameter` to `VecField`, use `StageParameterField`, or wrap another control and give it the `readOnly`
and `value` it receives. The path is the one that `bindings` uses, such as `transform.position` or `inputs.Wind`.

- `parameter-control.ts` finds the source, evaluates bindings and builds the edit. It repeats the engine's
  Response Mapping, so change both together.
- A bound field is read-only and shows the value for the current test inputs. **Unbind** writes that value and
  removes the binding in one undo step.
- The strongest source comes first: a replace Motion Track, then the binding or Property, then the authored
  value. Additive tracks and Reactive Drivers are listed after it. Focused previews have no session, so there
  is never a saved override or a running operation to show.
- `StageEditor.tsx` provides the context only for Nodes that the open record owns. Without it a field is plain,
  so Nodes inside a mounted Composition stay read-only.
- The value is always in the shape that the field stores. `parameter-control.ts` converts an input's value to it,
  such as a Material Parameter override or a Visual. A new kind of target needs a case there.
- `bindingTargets` decides what can be bound. A test in `composition-editor.test.tsx` fails when one of its
  targets, or a parameter in the engine contract, has no control.
- A Material Parameter keeps its Property or standard facet in its own value. `MaterialApplicationEditor` passes
  these as `own` sources, so the same menu also works outside a Stage.
- The Composition Contract panel lists the uses of each input. Opening one sets `reveal`: the
  `InspectorSection` whose `parameters` prefixes match opens, and the field takes focus. Give a new section
  with bindable fields its prefixes.
- Dragging a Composition's test input previews at once and saves nothing. Dragging a mount's input previews
  through the transient patch and saves on release.

### Full replacements

Any other edit sends the whole document. The engine updates the Stage in place when the resources, space and
mounted Layouts (same occurrences, Layouts and surfaces) are unchanged, and keeps the live Layout documents.
Otherwise it builds a replacement. If a live Layout cannot be admitted during an in-place update, the engine
also falls back to a replacement.

A visibility toggle also sends a temporary patch, so the picture changes before the edit is saved. A rejected
edit restores it. A second toggle made before the first is applied waits for the saved document, because a new
temporary patch replaces the previous one.

While a Stage is being edited, its replacement is prepared with the full-workspace framing. Do not
publish the authored framing and restore the workspace afterwards: the restore can wait a frame, and the
picture flashes with letterbox bars.

A replacement of the same Stage continues the preview: it keeps the playhead, each parked video and the running
video decoders. The document's `sampleTimeMs` is only the starting point, so do not restart from it when an edit
needs new resources, such as a new mask image. When a staged resource itself changes, the playhead still stays, but
videos get new decoders and parked videos are released.

A replacement with Layout surfaces is published one frame after it is admitted. Admission draws each Layout
before its `onshow` handler runs, so publishing in the same frame shows a Layout that is not set up yet.

### First picture

A new preview has no edit session, so its first document uses the authored framing. The editor keeps the
preview hidden, with the loading status visible, until the edit session and the camera inset are applied. The
host replies to `set-stage-camera-preview` only after drawing them, and the editor then reveals everything at
once. This happens once per preview lease, so later edits never hide the picture. If either step fails, the
editor shows the preview anyway.

A hidden preview must keep rendering at full speed, because loading spans many frames. Never hide a loading
preview with `opacity: 0`, `visibility: hidden` or an opaque cover. Chromium limits an iframe it does not draw
to about one frame per second, which adds seconds to the load.

The direct video Inspector stores **Enable Audio**, **Volume** and **Spatialize** on the placement.
An enabled soundtrack starts in stereo at volume 1. Canvas spatialization uses projected pan. World
offers pan or spatial mixing with distance and cone controls. Creating an Animation from an enabled
video asks for confirmation, and Undo restores the original placement and its soundtrack settings.

A Stage with videos waits up to half a second for already-converted videos to be confirmed, so it is built once
instead of once with placeholders and again with the videos. The wait ends when a video starts converting, and
each video is waited for only once.

## What can be edited

- Nodes authored directly in the open record. Nodes inside a mounted Composition can be inspected but not
  moved.
- A Composition input can be moved on the Stage only if it is exposed as a handle and bound to exactly one
  position, scale or pivot. The value is saved as an override in the Stage.
- A bound channel has no handle. Neither does an exposed input or a Mask or Deformation parameter that motion drives,
  because dragging would save an animated pose. A Node's own transform keeps its handles, and a drag starts from the
  displayed pose.
- In a Composition tab, the temporary camera and root cannot be selected.

### Groups

- The group moves, rotates and scales around the average position of its members. Canvas groups can only move.
- If a member's parent is also selected, only the parent is written.
- If one member cannot take the transform, the whole gesture is refused. Handles that would skew a member are
  not shown.
- A group is saved as one command.

### Other gestures

- **Pivot** (Canvas) changes pivot and position together so the picture does not move. They are saved as a pair.
- **Bounds** resizes with eight handles. The result needs a full document, not a delta.
- **Mask and Deformation** handles edit Visual Mask offset, rotation and scale, deformation pivots,
  directions, angles, scales and amplitudes, parameter-mode Interactive Ripple centers and radii, and
  individual populated Weighted Transform slots on writable Canvas artwork, flattened groups and World
  planes. Live drags update disposable Stage Parameters and synchronize the Inspector; release commits
  one undoable edit, and bound or motion-driven parameters hide their handles.
- **Dropping** an image, Animation, video or Composition onto a Canvas creates one node at that point. A drop
  made against an old revision is refused.
- **Lights** are shown as icons and guides. Their properties are edited in the Inspector.
- **Particle Emitters** draw their emission shape bounds (`point`, `box`, `circle`, `sphere`, `edge`,
  and dashed `mask-texture` rect) and primary emission direction arrow in both Canvas 2D and World 3D,
  strictly compiled out when `NOVELTEA_ENABLE_EDITOR_VIEWPORT` is off.
- **Colliders** of selected Nodes are drawn as edit-only wireframes, colored by role. Edit them in the Inspector.
- Ctrl or Cmd reverses snapping while held.

## Handles, picking and drawing

- Handles keep the same screen size at any zoom. Use one set of sizes, and one camera, for drawing, hover,
  picking and dragging. If they differ, handles miss the pointer.
- Handles draw after the game picture and its effects, and never take part in gameplay picking.
- Where Stage outputs overlap, picking, hover and drawing follow the same order. Transparent areas never block
  what is behind them.
- A handle that would behave badly at the current angle is disabled.
- `Renderer::set_editor_world_overlays()` draws outlines and the ground grid, and `draw_editor_gizmos()` draws
  the 3D handles. Handles must not need the outline masks, and a view showing only the grid must not allocate
  them. If a mask cannot be made, wireframes are drawn instead. That never holds back the game picture.
- Both callbacks are registered with `EngineTooling::set_focused_stage_overlay()`. Leaving Edit clears them.
- Hover requests carry a number (`hoverEpoch`). Ignore replies for an older one.

`set-stage-viewport-style` changes sizes, colors and opacity. Canvas and World have separate profiles, saved in
the user's settings by `editor/src/shared/user-config.ts`. A change waits until the current gesture ends.
Showing the hit regions is only for the Settings demo and is never saved.

## Viewport inspection

The Stage viewport toolbar provides a selection-scoped **Inspect** menu for editor-local diagnostics under
`NOVELTEA_ENABLE_EDITOR_VIEWPORT`: final output, solo R/G/B/A, Visual Mask coverage, deformation weights
(with channel selection), unclipped content and compositing bypass, plus neutral and displaced grid
wireframes, conservative bounds, Render Surface previews and committed native resource costs.

- `set-stage-viewport-inspection` carries `projectInstanceId`, `recordId`, `revision`, `requestSeq` and
  `selectionPath` (including nested Composition instances) and returns a `stage-viewport-inspection`
  snapshot from the committed native presentation (`engine/include/noveltea/stage_viewport_inspection.hpp`).
- Stale commands are rejected. Diagnostic state is never persisted to Project source, user settings,
  Undo history, exports or saves, and is excluded from release players.

### Output inspection

**Inspect in Preview** under a Stage Output in the Stage Inspector shows one output on its own, on black.
The request's `output` holds its position in `outputs` and a mode, or null.

| Mode | Shows | Needs |
| --- | --- | --- |
| Final | The whole Stage as usual, with the report below | |
| No Postprocess | The output after its bloom and Stage curve, before its passes | A postprocess pass |
| Bloom Threshold | The light that the threshold and soft knee let through | HDR and bloom |
| Bloom | The halo alone, at its intensity | HDR and bloom |
| HDR Intensity | Linear brightness before the curve: gray up to 1, then blue, green, yellow and red up to 2, 4, 8 and 16, magenta above | HDR |

- The report lists size, requested and used pipeline, scene format, views, memory and any fallback reason.
  It covers the output itself, not its flattened groups, its shadow maps or the inspection.
- A mode that is not available gives its reason and leaves the usual picture. Nothing is turned on.
- Only the last composition changes. Monitors, Visual Masks, input, clocks and replays keep the finished
  images. See `Engine::Impl::draw_focused_output_inspection()`.
- The page polls the native snapshot every 250 ms while an output is inspected and sends changes, so a
  resize or a failed draw updates the report. A seek that republishes the same revision keeps the mode.

## Camera

- Moving around changes only a view of the Stage. It never edits the authored camera, saves anything or enters
  Undo.
- The view is remembered for that record across new documents, and restored when the tab returns. Preview mode
  always uses the authored camera.
- Any new camera movement, framing or reset stops the smooth zoom that is still running.
- Edit fills the whole viewport and draws the camera's frame as a guide. Preview uses the normal game fit.
- The camera inset shows the authored camera while editing. The engine draws it and handles its dragging; the
  editor stores only its visibility, size and edge. The inset keeps HDR groups linear until the
  camera resolves to RGBA8. Its surface cache distinguishes storage requests even at the same size.
  It stays visible while an inspector value is dragged.

## Settings demo

Settings → Viewport (`WorldViewportSettings.tsx`) shows a live demo through `BuiltinViewportPreview`. It uses
the same engine and input code but a built-in scene and a session of its own, so it works with no Project open
and cannot reach one. `web/widget.html` accepts only that scene and its edits there. Changing
`builtin-viewport-scene.ts` may need the same change in the widget's allowed list.

## Motion timeline

`MotionTrackTimeline.tsx` edits the inline Motion Tracks of the open Stage or Composition. Selection, playhead and
drags are temporary, and a finished drag is one command. A reusable Motion Track can only be inspected here; open
its own editor to change it.

**Animate** in a field's source menu creates an inline track, its Ambient Motion Entry and a first lane in one
command. `motion-animate.ts` owns this:

- `animatableField` maps a field to its Motion Track channel and returns null where no track can write it. A new
  track target needs a case there.
- `shapeFrames` writes Keyframes, Pulse, Flicker and Sway as ordinary keyframes that start and end on the current
  value. A shape that does not fit the field returns null.
- Conflicts count with the test inputs, which the preview uses, and with the input defaults, which the engine
  validates.
- `planSaveReusable` and `planLocalCopy` convert the track of one entry. An inline track that anything else plays
  stays in place.

`commitNodeMotion` saves each plan. `MotionTrackTimeline` then selects the lane in `reveal` and returns the preview
to its live clock.

### Record and keys

An edit changes the base value unless **Record** is on. `motion-record-store.ts` holds the selected track, the
playhead and Record for each open timeline. None of it is saved.

- `recordable()` in `motion-record.ts` wraps every command that edits a field of an authored Node, from the Inspector,
  the Scene Tree and released viewport gestures. A new commit function for such fields must use it, or Record misses it.
- While Record is on, the command is built against the Nodes as the track poses them at the playhead, which is also
  what the Inspector shows. Fields that changed become keys, and their base values are put back. One command holds both.
- An edit that the track cannot take stays a base edit, and the reason appears above the viewport. That covers bound
  fields, fields that another track replaces, Model Nodes and lanes the playhead cannot reach in the segment tree.
- Record needs a selected inline track that replaces values. An additive track stores offsets, so it is refused.
- Play, **Live**, Preview mode, leaving the tab or selecting a catalog track turns it off.
- A gesture keeps the playhead and track of its release, because its command may wait in the queue.
- `timeInTrack` maps the preview clock to the track with its rate, the entry's rate and the loop, as the engine does.
- A drag of an Inspector value that the track already replaces shows only on release. The transient patch changes the
  base value, which the track hides.

The key button beside an animated field calls `commitKey`, which keys the shown value.

### Tracks follow their Nodes

`motion-node-tracks.ts` changes tracks in the same command as the Node:

- A duplicate gets copies of only the lanes that target it or its descendants. If another Node plays the track, the
  copy gets its own entry. An entry that animates only other Nodes is not copied.
- Deleting a Node removes its lanes, then empty tracks and their entries. The other lanes keep their times: a gap in a
  sequence becomes a longer hold of the lane before it, or a later first key.
- Deleting or renaming an inline track updates its entries. Scene cues that name it are not changed.

## Tests

- `noveltea_presentation_tests`: `tests/core/viewport_edit_overlay_tests.cpp` covers picking and gestures
- `noveltea_editor_viewport_readback_verifier`: drawn pixels
- In `editor/src/renderer/test/`: `stage-viewport-*.test.ts` and `.tsx`, `use-stage-transient-scrub.test.ts`,
  `builtin-viewport-*.test.ts` and `.tsx`, `motion-track-timeline.test.tsx`, `motion-animate.test.ts`,
  `motion-record.test.tsx` and `motion-node-tracks.test.ts`.
  `motion-track-native-roundtrip.test.tsx` needs `NOVELTEA_CLI_PATH` and `NOVELTEA_AUTHORING_NODE_ADDON`.

These scripts, in `editor/scripts/`, run the real Web preview in Electron. Build it first with `pnpm -C editor run engine:preview:build`:

```sh
xvfb-run -a pnpm -C editor exec electron scripts/certify-stage-transform-delta.cjs
```

- `certify-stage-transform-delta.cjs`: gestures, deltas and their speed. A delta must take under 5 ms and a drag
  sample under 1 ms (95th percentile).
- `certify-editor-viewport-pixels.cjs`: outlines and handles
- `certify-builtin-viewport.cjs` and `certify-packaged-builtin-viewport.mjs`: the Settings demo

Changes to pointer handling also need a check on a real display, especially under WSLg.
