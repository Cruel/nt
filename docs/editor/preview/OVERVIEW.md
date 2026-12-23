# Preview, Play and Debugging

## Owns / does not own

Owns everything that shows the game inside the editor: Play, previews of single records, viewport editing,
Material previews, and the debugging tools.

Folders: `apps/editor_preview/`, `engine/src/preview/`, `engine/src/devtools/`, and in
`editor/src/renderer/`: `preview/`, `authoring-renderer/`, `material-preview/`, `shaders/` and
`asset-profiler/`. Main files elsewhere are listed below.

Does not own:

- **How the game looks or plays:** [rendering](../../rendering/OVERVIEW.md) and
  [runtime](../../runtime/OVERVIEW.md).
- **Tabs and moving editors between groups:**
  [Persistent editor hosts](../workbench/PERSISTENT_EDITOR_HOSTS.md).
- **Unsaved edits and the native worker:**
  [Native authoring worker](../project/NATIVE_AUTHORING_WORKER.md).
- **Image thumbnails:** [Image thumbnail cache](../IMAGE_THUMBNAIL_CACHE.md). They do not use the engine.
- **What Tests contain:** [Test](../../engine/TEST.md).
- **Exported games:** [Export](../export/EXPORT_AND_PACKAGING.md).

## How it works

| Preview | Shows | Drawn by |
| --- | --- | --- |
| Play | The whole game | Engine in an iframe |
| Focused | One record, such as a Room, Stage or Layout | Engine in an iframe |
| Material and shader | A 2D Material on sample content | WebGL in the editor |

The iframe runs `apps/editor_preview`, built for the Web. For Play and focused previews:

1. The editor asks the native worker to prepare the current working revision, including unsaved edits. Play gets
   the compiled Project, and a focused preview gets a document for one record.
2. Main registers the files with `EnginePreviewServer` and returns a handle or manifest.
3. The editor sends a typed message over a MessageChannel. `web/widget.html` checks and downloads the files,
   then calls a C function.
4. Play loads through `PreviewHost` and `GameHost`, as a player does. A focused document goes to
   `FocusedPreviewPresenter`, which shows it only when it is complete.
5. Results and events come back over the same channel. While editing, finished viewport gestures become
   ordinary undoable commands.

Debugging data is collected in the engine. ImGui, the Play inspector, the Console and Trace panes and reports
only display it.

## Main files

Editor, in `editor/src/`:

- `shared/preview-protocol.ts`: all messages and their validators
- `shared/focused-preview-contracts.ts`: focused documents, manifests and limits
- `main/engine-preview-server.ts`: serves the engine and prepared files
- `renderer/hooks/use-preview-transport.ts`: sends commands, receives events
- `renderer/editors/preview/FullGamePreviewEditor.tsx`: the Play tab
- `renderer/preview/DerivedPreviewPane.tsx`: preview of one record
- `renderer/preview/focused-preview-coordinator.ts`: which result is current
- `renderer/preview/preview-host-pool.tsx`: which tab owns which iframe
- `renderer/preview/stage-viewport-transaction.ts`: gestures to commands
- `renderer/material-preview/`, `renderer/authoring-renderer/`: Material previews
- `renderer/shaders/`: shader compile results and source tab state

Between editor and engine:

- `web/widget.html`: the page in the iframe
- `apps/editor_preview/editor_preview_app.cpp`: C functions
- `apps/editor_preview/viewport_*`: handles, picking and camera

Engine and tools:

- `engine/src/host/preview_host.cpp`: Play commands
- `engine/src/host/focused_preview_presenter.cpp`: focused documents
- `engine/src/core/editor_runtime_protocol.cpp`: decodes commands, encodes snapshots
- `engine/src/preview/preview_bridge.cpp`: events to JavaScript
- `engine/src/devtools/`, `engine/include/noveltea/devtools_*.hpp`: Console, Trace, Snapshot
- `tools/project_authoring/native_focused_preview_preparation.cpp`: builds focused documents

## Common changes

### Add a message between editor and engine

Follow [the steps](ENGINE_PREVIEW_COMMUNICATION.md#add-a-command). The usual misses are the validator, the list
in `apps/editor_preview/CMakeLists.txt` and the final `command-result`.

### Show more of a record in its preview

1. Add the data in `native_focused_preview_preparation.cpp`, or `native_focused_room_projection.cpp` for Rooms.
   Add any files it needs to the manifest.
2. Extend the shape in `focused-preview-contracts.ts`, the checks in `web/widget.html` and the decoder in
   `editor_runtime_protocol.cpp`.
3. Use it in `focused_preview_presenter.cpp`. Prepare first, then publish.
4. If other records can change it, add the link in `tools/project_authoring/semantic_graph.cpp`, or the preview
   goes stale. See [dependency graph](../project/AUTHORING_DEPENDENCY_GRAPH.md).

### Add a preview to an editor

1. Use `DerivedPreviewPane` with a `root`. Do not add a new iframe or renderer.
2. For a new kind, add it to `focused-preview-contracts.ts`, `focused-preview-adapters.ts` and steps 1 to 3
   above.
3. Choose a `shortcutFrameMode`; see [Hotkeys](../HOTKEYS.md).

### Change a viewport tool or handle

1. Change `viewport_edit_overlay.cpp`, or `viewport_gizmo_2d.cpp` or `viewport_gizmo_3d.cpp` for the shape.
2. If the saved result changes, update `stage-viewport-transaction.ts`.
3. Read [Stage viewport](STAGE_VIEWPORT.md) for the release and Undo rules.

### Show a new debugging value

1. Add it to the Snapshot, Console or Trace, as described in
   [Developer debugging](../../runtime/DEVELOPER_DEBUGGING.md#what-to-look-at).
2. Encode it for the editor: game state in `editor_runtime_protocol.cpp`, the rest in `editor_preview_app.cpp`.
   Then extend `preview-protocol.ts`.
3. Show it in `FullGamePreviewEditor.tsx` and `engine/src/ui_debug_imgui.cpp`.

### Change a Material preview

Follow [Material preview renderer](MATERIAL_PREVIEW_RENDERER.md).

## Rules

- Previews never change the Project. Only an accepted command does, on release or by an explicit action.
- Moving the camera, playing and test values are never saved.
- Keep the last good picture until a new one is complete.
- Drop results for an old Project, revision, lease or sequence number.
- Play uses the player's load path. Do not add a second one.
- Validate every message on arrival. Never add a general JSON command.
- The renderer gets handles, never file paths.
- Handles and overlays never affect gameplay picking.
- Keep viewport tools, ImGui and the asset profiler out of players.
- Debug panels never keep their own runtime state.

## Testing

- Editor: `pnpm -C editor exec vp test run <file>`, with files from `editor/src/renderer/test/` named in each
  reference. Protocol changes always need `preview-protocol.test.ts`.
- `noveltea_host_tests`: Play, focused presentation and `editor_runtime_protocol_tests.cpp`
- `noveltea_presentation_tests`: viewport tools
- CTest `native_authoring_semantic_graph`: which records a preview depends on
- Changes to C++ or `web/widget.html` reach the editor only after
  `pnpm -C editor run engine:preview:build`.

## Read more

- [Engine preview communication](ENGINE_PREVIEW_COMMUNICATION.md): messages, polling, security
- [Focused previews](FOCUSED_PREVIEWS.md): preparing and publishing one record, time, Controllers
- [Stage viewport](STAGE_VIEWPORT.md): gestures, handles, camera
- [Play and Test playback](PREVIEW_AND_TEST_PLAYBACK.md): loading, stale sessions, Tests, recording
- [Developer debugging](../../runtime/DEVELOPER_DEBUGGING.md): Console, Trace, ImGui, finding input problems
- [Asset profiler](ASSET_PROFILER.md): the Asset Performance panel
- [Material preview renderer](MATERIAL_PREVIEW_RENDERER.md) and
  [Authoring WebGL renderer](AUTHORING_WEBGL_RENDERER.md): previews without the engine
- Plan: [video authoring](../plans/VIDEO_AUTHORING.md)
