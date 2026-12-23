# Developer Debugging

<!-- not-in-repo: build/ -->

Developer builds collect debugging information in the engine. The Dear ImGui overlay, the Play inspector, the
editor's Console and Trace panes, the RmlUi Debugger controls and exported debug reports all show the same
data. None of them may keep its own copy of runtime state, its own input log or its own way to change the game.

## Which builds have it

`NOVELTEA_ENABLE_DEVTOOLS` decides at compile time. It is on by default in Debug builds and off otherwise, and
it does not affect ordinary logging.

| Build | Data and RmlUi Debugger | Dear ImGui | Sent to the editor |
| --- | --- | --- | --- |
| Native sandbox or player with devtools | yes | yes, if the ImGui library is available | no |
| Web player with devtools (`web-release-devtools`) | yes | yes | no |
| `web-editor-preview` | yes | no | yes |
| Production player | no | no | no |

The editor preview and the Web player share an engine target, so CMake rejects building both in one
configuration.

## What to look at

- **Devtools Snapshot: what is true now?** Host state, pointer position, RmlUi contexts and focus, world
  Hotspots, video decoding, and the Runtime Debug Snapshot as its runtime section.
- **Console: what was reported?** Lua `Debug` and `print`, runtime diagnostics, RmlUi messages, and debugger
  changes, both accepted and rejected. It keeps 1,000 records.
- **Trace: why did this input stop here?** One record for each pointer event, from host coordinates through
  RmlUi, Layout and gameplay admission to the world hit test. Similar movements are merged. It keeps 2,000
  records.
- **Debug report:** all of these, saved together by **Export Debug Report**.

Console and Trace share one sequence, so their records can be matched. Starting a new runtime adds a boundary
record and does not clear them. `lua-candidate` in the Console marks output from a runtime that failed to
load.

When adding to them:

- Add state to the Snapshot, messages to the Console and input decisions to the Trace.
- Record what actually happened. `world_evaluated` means a hit test ran, not that an event arrived. Attach
  RmlUi details only if RmlUi received that event.
- Console text is converted to valid UTF-8, with other bytes written as `\xNN`, so that JSON export cannot
  fail.
- In builds without devtools, `Debug` functions still exist and do nothing.

## Dear ImGui overlay

- `F10` shows or hides it. `Shift+F10` resets the window layout.
- On Android, hold two fingers still for one second and release to show or hide it. Hold for three seconds to
  reset the layout and show it. The second finger must land within 200 ms of the first. Moving more than 12
  logical pixels, a third finger or losing focus cancels it.
- The host handles these before RmlUi and gameplay (`engine/src/host/host_input_router.cpp`).
  The first finger may already have reached the game, because delaying every touch would be worse.
- The overlay draws in the renderer's `ViewDebugUI` slot. Never give it a fixed view number, because video
  conversion shifts the views.
- **Developer UI** scales ImGui and the RmlUi Debugger separately, from 50% to 250%.

## RmlUi Debugger

RmlUi's own Debugger shows elements, styles and data models. It covers the whole window and ignores the
Project's scaling. The editor only shows or hides it and picks a context. Do not rebuild its inspector in
React. Hiding it also stops the outlines in the inspected context.

## Performance figures

The overlay's **Render** section shows the GPU and has two switches:

- **VSync**, on by default. Turn it off to compare frame times without the display's limit. Some Android
  drivers limit frames anyway.
- **Render Perf Logging** prints about one report a second, to the terminal, the browser console or logcat.
  `--render-perf` does the same from startup in the desktop and Web players.

| Line | Shows |
| --- | --- |
| `[frame-perf]` | Engine frame rate and average time for events, jobs, assets, runtime, layout and rendering |
| `[perf]` | RmlUi passes, layers and filters. Its `fps` counts its own frames, not the game's |
| `[ui-contexts]` | RmlUi contexts kept, empty and drawn. Compare before and after closing a Layout that causes lasting slowness |

These are CPU times. `render_ms` includes `bgfx_frame_ms`, which may include waiting, so neither is GPU time.

Video decoding is reported separately. Hardware decoding is `confirmed` only when the current picture came
from a hardware decoder. A graphics device that merely exists proves nothing. The editor's Play tab is a Web build,
where the browser decodes, so values from the native decoder do not exist there. See
[Web decoding](../assets/NATIVE_VIDEO.md#web-decoding).

## Finding out why a click does nothing

Use the Feature Lab **Rooms & Interactions** scenario, which has a wall button and a bedroom door. Move the
pointer over one and read the Trace. A working click shows, in order:

1. the pointer maps to a point in the game picture
2. RmlUi does not take it, or the element lets clicks through
3. the event is admitted to gameplay, without a UI or modal block
4. a world hit test runs and finds the expected Hotspot
5. the Snapshot shows that Hotspot as hovered

Look for the first step that differs. If RmlUi took the event, look at the element's `pointer-events`. If the
hit test ran and found nothing, look at the shape, mask or order.

## Files

- `engine/include/noveltea/devtools_*.hpp`: Snapshot, Console, Trace and report types
- `engine/src/devtools/`: Console, Trace and the ImGui renderer
- `engine/src/ui_debug_imgui.cpp`: the overlay; `ui_debug_stub.cpp` replaces it in other builds
- `Engine::Impl::devtools_snapshot()` in `engine/src/engine.cpp`: builds the Snapshot
- `engine/src/host/debug_ui_command_executor.cpp`: carries out overlay commands

The transport to the editor is in
[Engine preview communication](../editor/preview/ENGINE_PREVIEW_COMMUNICATION.md).

## Checks

`noveltea_host_tests` covers the Console and Trace buffers and input routing. These check that builds include or leave out the
right parts:

```sh
bash scripts/check-native-devtools-symbols.sh build/linux-debug/apps/player/noveltea-player on
bash scripts/check-native-devtools-symbols.sh build/linux-release/apps/player/noveltea-player off
node scripts/check-web-editor-preview-exports.mjs build/web-editor-preview/apps/editor_preview/index.js on
```

For the Web player, build `noveltea-player` with `web-release-devtools`, then check that F10 works:

```sh
node scripts/web-player-package-smoke.mjs --build-dir build/web-release-devtools --imgui \
  --package /path/to/feature-lab.ntpkg
```

The Feature Lab Tests `rooms-interactions-flow` and `rooms-interactions-ui` cover the scenario above.
