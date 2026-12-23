# Engine Host, Platform Layer and Modules

## Owns / does not own

Owns what holds the engine together: startup, the frame loop, input, the window, background jobs, the player
and sandbox programs, and the split into libraries.

Folders: `engine/src/host/`, `engine/src/platform/`, `engine/src/jobs/`, their headers under
`engine/include/noveltea/`, `apps/player/` and `apps/sandbox/`.

Files directly in `engine/src/` are listed here too, but most belong to another guide:

- **`stage_*`, `world_*`, `runtime_presentation_bridge.cpp`:** [rendering](../rendering/OVERVIEW.md).
- **`active_text*`:** [text](../rendering/TEXT_IMPLEMENTATION.md).
- **`runtime_audio_adapter.cpp`, `cinematic_video_host.cpp`:** [assets, audio and media](../assets/OVERVIEW.md).

Does not own:

- **Gameplay, Flow and saves:** [runtime](../runtime/OVERVIEW.md).
- **Records and the compiled project:** [domain model](CORE_DOMAIN_MODEL.md).
- **Documents and widgets:** [runtime UI](../ui/OVERVIEW.md).
- **Preview pages, Play and devtools:** [preview and debugging](../editor/preview/OVERVIEW.md).
- **CMake, Android and Web packaging:** [build](../build/OVERVIEW.md).

## How it works

### Libraries

The engine is six static libraries. Each may use only the ones below it:

| Library | Holds | May use |
| --- | --- | --- |
| `noveltea_domain` | Definitions, IDs, values, state | none |
| `noveltea_content` | JSON codecs, packages, manifests | domain |
| `noveltea_runtime` | Session, Flow, commands, saves | content, domain |
| `noveltea_presentation` | Snapshots, operations, mounted Layouts | runtime, domain |
| `noveltea_script_lua` | Lua VM and bindings | runtime, domain |
| `noveltea_engine` | Host, platform, renderer, UI, audio, assets | all of them |

SDL, bgfx, RmlUi, miniaudio and ImGui appear only in `noveltea_engine`. When a lower library needs a service
from above, it declares an interface that the upper one implements.

A folder does not decide the library. The two `core/` folders hold files from four of them.
`cmake/NovelTeaModuleFileClassification.cmake` is the list.

### Startup and the frame

1. A program fills `PlatformConfig` and `EngineConfig` and calls `Engine::initialize()`. The player first reads
   `player.json` and mounts the package.
2. `Engine::Impl::initialize()` starts, in order: jobs, platform, assets, renderer, audio, scripts, RmlUi,
   devtools. Then it loads the project. A failure undoes what was started.
3. `GameHost::load_compiled_project()` builds the new game to one side and swaps it in only if every step
   succeeds. It accepts a `.ntpkg` package, or compiled JSON for previews.
4. `Engine::Impl::tick()` runs one frame:
   1. `Platform` collects SDL events. `HostInputRouter` offers each one to devtools, UI and gameplay in turn.
   2. Background jobs and assets progress.
   3. `GameHost::advance()` runs the session once and applies its single publication to the UI and
      presentation.
   4. `LayoutRealizer` updates documents, then `render()` draws the frame.
5. Results from audio, animation and UI are queued as typed inputs for a later dispatch.

Everything above runs on the owner thread. Jobs use a thread pool, or run there in small steps where threads
are off. Results always return on the owner thread.

`EngineTooling` adds what previews, the sandbox and tools need.

## Main files

- `engine/src/engine.cpp`: startup, frame, rendering order, shutdown
- `engine/src/host/engine_impl.hpp`: everything `Engine::Impl` owns
- `engine/include/noveltea/engine.hpp`, `engine_tooling.hpp`: public interface

In `engine/src/host/`:

- `game_host.cpp`: loading, dispatch, publication, reset, save load
- `host_input_router.cpp`: SDL event to normalized event, and who receives it
- `layout_realizer.cpp`, `presentation_layout_reconciler.cpp`: mounted Layouts to documents
- `stage_controller_host.cpp`: when Stage Controller callbacks run
- `screenshot_capture.cpp`: captures
- `job_executor_bootstrap.cpp`: threaded or cooperative jobs

Elsewhere:

- `engine/src/platform/sdl/sdl_platform.cpp`: window, events, surface size, time
- `engine/src/jobs/scheduler_core.cpp`: priority, cancellation, completion
- `apps/player/main.cpp`: player startup and storage; `engine/src/core/player_bootstrap.cpp` reads
  `player.json`
- `apps/sandbox/sandbox_app.cpp`: test program and its options

## Common changes

### Add a source file

1. Choose the lowest library that can own it, and add it to
   `cmake/NovelTeaModuleFileClassification.cmake`. Configuration fails for an unlisted file.
2. Build `module-boundary-policy`. If an include is refused, move the code or add an interface. Do not add an
   exception.

### Add an input or gesture

1. Add the kind to `NormalizedHostEventKind`, and fill it in `normalize_host_event()`.
2. Route it in `HostInputRouter::route()`, and return an action in `HostInputRouteResult`.
3. Apply the action in `Engine::Impl::handle_events()`. Do not decide there who receives it.
4. Test in `tests/host/host_input_router_tests.cpp`.

A new player action also needs an entry in `engine/include/noveltea/core/input_actions.hpp`.

### Add work to the frame

Put it in the owner that needs it, and call it from `Engine::Impl::tick()`. Check that it does nothing while
the game is suspended or loading.

### Move work to a background job

Implement `jobs::JobTask`. `step()` must do a small piece of work and return `Yielded`, because Web may run it
on the owner thread. Change engine state only in `complete_on_owner()`.

### Add a player option

1. Add it to `PlayerBootstrapConfig` and its reader in `engine/src/core/player_bootstrap.cpp`.
2. Pass it on in `apps/player/main.cpp`.
3. Write it to `player.json` in the [export](../editor/export/EXPORT_AND_PACKAGING.md).
4. Test in `tests/core/player_bootstrap_tests.cpp`.

### Change loading, reset or shutdown

Read [Internal host contracts](HOST_INTERNAL_CONTRACTS.md) first. The order matters.

## Rules

- Dependencies point downward only. See the [module boundary policy](MODULE_BOUNDARY_POLICY.md).
- `engine.hpp` must not expose backend types. Host headers are private.
- `GameHost` alone dispatches to the session. Backends, UI and callbacks queue inputs, and never dispatch from
  inside a dispatch.
- A failed load, reset or save load leaves the previous game running.
- Results from an old session or backend generation are dropped.
- `Engine` puts frames together. Do not give it gameplay, Flow or save rules.
- Focus loss does not pause the game. Only minimizing or going to the background does.
- Never block the browser's thread, including during shutdown.

## Testing

- `noveltea_host_tests` (`tests/host/`): loading, input, Layouts, captures, Stage Controllers
- `noveltea_asset_tests` (`tests/jobs/`, `tests/surface_tests.cpp`): jobs and surfaces
- `noveltea_sdl_cursor_smoke_tests`: cursors
- `cxx-policy`: libraries, public headers, compiler rules
- Changes to the frame, input or drawing: the sandbox captures in [Build and Verify](../build/BUILD_AND_VERIFY.md),
  and a Web build

## Read more

- [Internal host contracts](HOST_INTERNAL_CONTRACTS.md): input order, touch, loading, shutdown, and which test
  covers each behavior
- [Module boundary policy](MODULE_BOUNDARY_POLICY.md): when an include or link is refused
- [C++ dependency policy](CXX_RUNTIME_DEPENDENCY_POLICY.md): before adding or upgrading a library
- [Hotspots](HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md): one feature across the editor, runtime and drawing
- [CMake options](../build/CMAKE_OPTIONS.md): threads, devtools and optional features
- `docs/adr/` says why decisions were made. For work across areas, start with
  [editor viewports](../adr/0004-native-editor-viewport-authority.md),
  [CLI rendering](../adr/0006-single-executable-cli-rendering.md),
  [Room and Stage ownership](../adr/0008-room-stage-ownership-continuity-and-spatial-interaction.md) or
  [profiles and the VN loop](../adr/0011-player-profile-rollback-and-vn-player-loop.md)
