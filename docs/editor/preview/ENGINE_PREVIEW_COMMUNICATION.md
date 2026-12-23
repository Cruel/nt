# Engine Preview Communication

How the editor talks to the engine inside a preview iframe, and how to add a command or an event.

- What focused previews show, and how they are published: [Focused previews](FOCUSED_PREVIEWS.md)
- Editing in the viewport: [Stage viewport](STAGE_VIEWPORT.md)
- Loading and running the whole game: [Play and Test playback](PREVIEW_AND_TEST_PLAYBACK.md)

## The path of a message

| Step | File |
| --- | --- |
| Message types and runtime validators | `editor/src/shared/preview-protocol.ts` |
| Editor side of the channel | `editor/src/renderer/hooks/use-preview-transport.ts`, `use-engine-preview.ts` |
| Iframe component | `editor/src/renderer/components/engine-preview.tsx` |
| Iframe side: checks, file staging, calls into the engine | `web/widget.html` |
| C functions JavaScript can call | `apps/editor_preview/editor_preview_app.cpp`, `viewport_edit_bridge.cpp` |
| List of those functions | `apps/editor_preview/CMakeLists.txt` |
| Engine events back to JavaScript | `engine/src/preview/preview_bridge.cpp` |
| Local server for the engine files and assets | `editor/src/main/engine-preview-server.ts` |

`web/widget.html` is only the editor's preview page. `web/shell.html` is the page for the sandbox and ordinary
Web builds. Keep game startup, demos and toolbars out of the widget.

Electron IPC sets up a preview: `getEnginePreviewSession()` returns the address, origin and a session token
for the open Project. After that, everything goes over a MessageChannel.

## Handshake

1. The widget reads the token from its address and sends `noveltea-preview-hello` to its parent.
2. The editor checks the source window, origin, version and token (`validatePreviewHandshake`).
3. The editor creates a MessageChannel and gives one port to the iframe. Later messages use only that port.
4. The widget sends `ready`, which lists its capabilities.

Only the hello may use the `'*'` target, because the iframe does not know the editor's origin yet.

Wait for `ready` before sending a mode or document. Each `ready` starts a new engine, so Play loads the game
again after it. An iframe that stays open while hidden remains ready.

When the tab moves, hides or closes is described in
[Persistent editor hosts](../workbench/PERSISTENT_EDITOR_HOSTS.md). Two rules matter to message code:

- A preview preparing its first picture is `active=true, visible=false`: transparent, but still running. Never
  hide it with CSS. Chromium would stop its animation frames and the picture would never finish.
- An inactive preview is `active=false, visible=false`. The widget stops the engine loop, but the channel stays
  open. Only `set-preview-activity` suspends a preview; losing keyboard focus does not.

## Messages

`EditorToPreviewMessage` and `PreviewToEditorMessage` in `preview-protocol.ts` are the full list.

- Every command has a `requestId` and ends in one `command-result`. A payload, if any, comes before it.
- A command the widget or engine cannot do must fail. Do not report success for `Unhandled` input or for a
  presentation change that failed.
- Send exact IDs: `exitId`, `edgeId`, `optionId`, or a typed subject. Never send a list position or
  direction.
- `runtime-primary-activate` runs the one clear default action, or opens the menu. `runtime-open-verb-menu`
  only opens the menu. `runtime-run-interaction` runs a complete command and needs no offer. Keep them
  separate.
- Coordinates run from 0 to 1.
- 64-bit numbers cross as unsigned decimal strings.
- Animation progress is never sent. The engine owns it.

### Capabilities

The widget announces what this build can do. Check a capability before offering its controls. Capabilities
from optional native code appear only if the functions exist: `preview-player-v1`, `asset-profiler-v1` and the
devtools set returned by `noveltea_devtools_capabilities()`.

### Engine settings

`set-engine-settings` changes a running preview without reloading it: `showFpsCounter`, `fpsCap`,
`rmluiRasterSnap` and `assetMemoryPolicy`. The memory policy carries final byte limits, never a Project policy
ID, and only Play sends it. None of these change what a player gets.

### Resizing

The iframe always fills its space, and the engine does the fitting and the bars. The widget sends only the
latest size and skips repeats. A change of screen pixel density is also a resize: the document and game state
stay, and text is drawn again.

### Mouse wheel

Previews sit in a layer outside the editor's scroll area, so the browser cannot scroll the right pane.

- With `editor-scroll`, the default for derived previews, the widget takes the wheel event before SDL and
  sends `preview-wheel`. The editor scrolls from the preview's placeholder outward
  (`editor/src/renderer/preview/preview-wheel-routing.ts`).
- Each event carries the ID of the current owner, so late events from an earlier owner are dropped.
- With `preview-input`, used by Play, the engine gets the wheel. Ctrl and Meta wheel gestures always go to the
  engine.
- In a viewport being edited, the wheel zooms the camera.
- Do not use Electron's `before-mouse-event`. It did not deliver wheel events reliably under WSLg.

Keyboard rules are in [Hotkeys](../HOTKEYS.md).

## Debugging data

These need a build with devtools. What the data means is in
[Developer debugging](../../runtime/DEVELOPER_DEBUGGING.md).

- `runtime-debug-snapshot` is sent when the game state visible to the debugger changes. The widget compares it
  every 250 ms, ignoring revision numbers and rounding play time to seconds. It comes from the engine's last
  published state, not from the UI. `gameplayPaused` is the game's own pause, not a hidden preview.
- `devtools-snapshot` answers a request and has the runtime snapshot as one section. Do not copy runtime fields
  to its top level.
- `devtools-console-delta` and `devtools-trace-delta` are polled every 100 ms while Play is visible. Each asks
  for records after a sequence number and says when older ones were lost. Clearing keeps the numbering, so old
  records cannot come back.
- `devtools-set-rmlui-debugger` shows the RmlUi Debugger and picks its context. Unknown names fail.
- `devtools-request-debug-report` returns one object made by the engine. Save it as it is; never rebuild it from
  panels.

Asset profiler messages are in [Asset profiler](ASSET_PROFILER.md#transport).

The Interaction resolver panel in Play explains why a Verb is offered. It compares authored offers with
`verbOffers` in the snapshot, and the snapshot is right. It must mark what it cannot know, such as Lua results,
as conditional.

## Preview player

Play can change the player's Profile, voice language and Rollback through `preview-player-request`
(`editor/src/shared/preview-player-protocol.ts`).

- Preview never uses the player's real Profile or save files. Each game load starts with defaults and memory-only
  slots. Restarting gameplay, loading a save or rolling back keeps the Profile.
- Each request carries the lease and the engine's session and backend generations, from
  `preview-player-handle`. An old handle is rejected without changes. Never swap in the newest numbers for the
  caller.
- Only `preview.profile.reset` may return a newer handle, because it reloads the game.
- These requests never change authored data.

## Videos that are not ready

Play starts even if some videos are still being converted.

1. When the game needs one, `MandatoryAssetGate` pauses it and the snapshot shows `deferredVideoWait`.
2. The editor moves that video to the front of the import queue, then sends `runtime-install-prepared-video`
   with the session and wait generations. Late results for another wait are rejected.
3. In placeholder mode it sends `runtime-install-placeholder-video` instead. That needs the video's verified
   timing and valid markers. If they are missing, it reports `simulation-unavailable`; never guess a duration.
4. When the real video is ready it replaces the placeholder and keeps the position, without repeating markers.

Placeholders exist only in the editor. Packages reject them. Exports and previews at export quality wait for the
real video.

## Add a command

1. Add the message to `EditorToPreviewMessage` and check every field in `isEditorToPreviewMessage()`.
2. Add a method in `use-preview-transport.ts`.
3. Handle it in `web/widget.html`: call the engine, then send `command-result`.
4. Export a small C function from `editor_preview_app.cpp` and add its name to the list in
   `apps/editor_preview/CMakeLists.txt`. If it is a devtools function, put it in that conditional list and in
   `scripts/check-web-editor-preview-exports.mjs`.
5. Put the behavior in the engine, behind `PreviewHost` for gameplay.
6. Test in `preview-protocol.test.ts` and the matching `preview-widget-*.test.ts`. Tests that mock the preview
   controller may need the new method.

Give each command its own type. Never add a general JSON command or an eval.

## Add an event

1. Add it to `PreviewToEditorMessage` and `isPreviewToEditorMessage()`.
2. Declare the function in `engine/include/noveltea/preview_bridge.hpp` and implement it in `preview_bridge.cpp`
   with `EM_JS`. Convert strings with `UTF8ToString`; never build JSON by joining text.
3. Call it from the engine and handle it in the editor.

## Security

- Validate every message when it arrives, in both directions. TypeScript types prove nothing at run time.
- Use IPC only for setup. Never expose `ipcRenderer`, a general `invoke`, files or server controls to the
  renderer. See [IPC trust boundary](../IPC_TRUST_BOUNDARY.md).
- The server listens on `127.0.0.1` only. Assets are reached through handles that end with the lease or Project
  session, never through paths.
- All previews of a Project share one server session. Reloading one iframe must not change its token, or the
  others stop working.
- Do not replace the iframe with `webview`, `BrowserView`, a native child window or a WebSocket service.

## Building it

`pnpm -C editor run engine:preview:build` builds the engine for previews with the `web-editor-preview` preset.

`editor/src/main.ts` turns off Chromium's GPU block list and allows software WebGL, because WSL2 often has no
usable GPU.

Startup flags such as `--preview-widget` are for starting the engine. Send content as messages, not flags.
