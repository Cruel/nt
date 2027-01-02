# Internal Host Contracts

Rules for the owners in `engine/src/host/`. Read this before you change loading, reset, shutdown, input
routing or Layout realization. The [architecture guide](OVERVIEW.md) shows how they fit together.

These headers are private. Applications use `Engine` and `EngineTooling`. Do not turn the contracts into a
second public host API or a service locator.

## Runtime dispatch and publication

- `GameHost` owns the running game and is the only caller that dispatches to it. It returns
  `runtime::RuntimeDispatchResult` directly.
- An accepted result means only that the runtime did not fail. It does not promise a new publication.
- Events and diagnostics from a dispatch are ordered output. They must not cause another dispatch from
  inside it. A nested dispatch is rejected, and later results are queued with `enqueue_runtime_input()`.
- Every queued completion carries the GameHost session generation and the backend generation. If either has
  been replaced, the completion is dropped with a diagnostic.
- `GameHost` pushes immutable values to the UI through `RuntimeUiHost`. The UI has no session pointer.
- `HostRuntimeDiagnosticRecord` pairs each diagnostic with the `HostFrameStage` that produced it.

## Input routing

`HostInputRouter` is the only place that decides who gets an input. The order is `kHostInputRouteOrder`:
platform lifecycle, devtools, RuntimeUI, mounted Layouts, then gameplay. Devtools may observe an input
without consuming it.

### World pointer

After the router admits a pointer to gameplay, `StageInputController` (`engine/src/stage_input.cpp`) does
the hit test against the committed Stage frame.

- A successful release returns the resolved target. Interactions go through subject selection and Room Exits
  through navigation, so pointer and keyboard use the same runtime path.
- Losing admission, focus or touch, replacing the presentation, resetting, pausing a preview and shutting
  down all cancel hover, press and capture before any runtime work is submitted.
- A focused preview uses its own controller, `m_focused_stage_input`.

### Actions

The router turns keys, gamepad buttons and gestures into actions, using the current context: Hide UI, Shell,
modal Stage Activity, VN or Exploration.

- The order is devtools, unhide, Shell, modal Cancel or Back, RuntimeUI and scrolling, VN actions, then
  Controller actions.
- System Back is its own event. It is not a remappable Escape key.
- An action owns its key from press to release, even if the context changes. When the context, bindings or
  generation change, held actions are released once and do not count as a new press.
- Update the context at publication and frame boundaries, even when no input arrives.
- Settings binding capture runs after devtools and before Shell navigation. It claims the whole key press and
  saves through the active profile.

### Touch

- A touch action is decided only on release, and only if nothing claimed the single-finger gesture.
- The first RmlUi hit decides who owns scrolling.
- ActiveText owns a tap but gives up a swipe. Moving past the tap radius cancels the RmlUi press without a
  click. Other UI controls keep the tap.
- `route_action_touch()` recognizes only single-finger taps and swipes. A second finger cancels the pending one.
- Multi-touch gestures exist only for devtools, in `route_devtools_touch()`, which runs first and cancels the
  pending one.
- Mouse events generated from touch must not cause a second action.
- Distances are logical host pixels: 12 for a tap, at least 48 for a swipe, and the main axis at least 1.25
  times the other.

### Gamepad analog input

`HostInputRouter` normalizes SDL gamepad stick axes to `[-1, 1]` (positive Y down) and trigger axes to
`[0, 1]`. Trigger axes keep their existing digital midpoint routing (`>= 16384` presses `GamepadL2` /
`GamepadR2`) alongside the normalized analog sample.

- Device selection tracks the most recently meaningfully active connected gamepad, ignoring resting drift
  below `gamepad_active_stick_threshold` / `gamepad_active_trigger_threshold`. A full
  `StageControllerAnalogState` snapshot is forwarded whenever the active device updates or switches so
  stale axes from a previous device cannot linger.
- Focus loss, blocking UI, modal entry and removal of the active device zero analog samples across all
  Controllers (including `unscaled`-clock Controllers). Gameplay pause zeroes `gameplay`-clock
  Controllers while leaving eligible `unscaled`-clock Controllers active.
- Resumption after any clear requires a fresh admitted sample. Analog samples are disposable and never
  enter Save data or Replay.

### Pointer lock

`StageControllerHost` owns the lock state and its single owner. `Engine::Impl::sync_pointer_lock` runs
before every event and at the end of event handling. It checks that nothing else needs the mouse, passes each new request to
`Platform` and applies the answer. Requests have an identity, so the platform starts over when the owner
changes. SDL desktop windows answer at once. Web answers later. Android answers `denied` with reason
`unavailable`.

- While the lock is held, `HostInputRouter` takes every mouse event before DevTools and RmlUi. It gives the
  event to the owner without a position, and publishes no pointer update or wheel action.
- The first physical Escape press releases the lock. Its repeats and its release are consumed. This runs before
  semantic mapping, so it can never cancel or pause. Gamepad East and Android Back are not intercepted.
- Focused `LayoutSurface` panels sit below pointer lock, DevTools, Shell and Hide UI. Their Escape press
  blurs focus, cancels capture and claims the physical key through release before `ModalActivity` cancel,
  layout dismissal or Exploration; focus handoff calls `HostInputRouter::clear_held_actions()` and clears
  gamepad analog state. A secondary touch while a panel holds `panel_capture_pointer` cannot leak to
  gameplay or Stage Controllers.
- A button pressed under the lock also has its release consumed after the lock ends, so it cannot click.
- Acquisition cancels hover, presses and captures in RmlUi, Layout Surfaces and world input.
  `CursorAuthority` keeps its requests but realizes nothing until release, then resolves at once.
- Loss of focus, a blocking Layout, the Shell, hidden UI, visible DevTools, Controller Replay, a paused owner
  clock, an Activity change, settlement, a fault or unmount ends the lock. `clear_input` alone does not,
  because keyboard events consumed by the UI also call it.
- Only a new request starts another lock. State and deltas never enter Save data or Replay.

On Web, `web/pointer_lock.js` owns the browser side. Runtime code sees only `RelativePointerStatus`.

- SDL relative mode stays off, because SDL would ask for a lost lock again on the next press.
- A request uses an active user gesture, or waits for the next mouse press on the canvas or key press other
  than Escape. Ending the request also ends the wait.
- One browser call runs at a time. A grant that nobody wants any more is given back. A new owner then starts
  its own request.
- A refusal gives `denied` with reason `refused`. A lock the browser ends gives `released` with reason
  `browser`, or `focus` when the window lost focus first.
- Browsers differ on whether the unlocking Escape reaches the page. The adapter hides that press and its
  repeats, so it cannot cancel. The next Escape is ordinary.
- The browser can hold the pointer slightly longer than the owner, and SDL can queue input from before the
  unlock. `HostInputRouter` drops that motion, wheel and press input, because its position is meaningless.

## Layout realization

`layout_realization_contracts.hpp` holds the requests to realize, remove or recreate a mounted Layout.
`RuntimeLayoutManager` in the presentation library decides what is mounted. `LayoutRealizer` alone turns that
into RmlUi documents, and is not a second manager.

Every request carries a host generation, and a stale request is rejected. A realize request also carries the
presentation revision, instance identity and policy, composition group, document and source.

## Loading and lifecycle

Each change below either completes or leaves the previous game running.

### New game or project reload

`GameHost::load_compiled_project()` does this in order:

1. Decode, certify Lua, construct, start and optionally stop the candidate. A package candidate reads its own
   assets, never the live project's.
2. Prepare host resources with the candidate's assets (`prepare_candidate`).
3. Swap the candidate's `project` mounts into the live `AssetManager`. No earlier failure changes them.
4. Detach the current UI bindings, host resources and presentation port. End old presentation work with
   `ProjectReload`.
5. Install the candidate, commit its resources, and attach its UI and system Layouts.
6. Advance both generations, then destroy the old game.

A failure in steps 4 or 5 restores the old mounts, resources, bindings and profile before it returns.

### Reset, save load, rollback and Profile title

These replace the session inside the running game, with a new Lua VM and presentation port. The candidate
may wait several frames for mandatory assets, and `GameHost` refuses other dispatches until
`settle_runtime_replacement()` finishes. Success advances both generations and rebinds the UI and Shell. On
failure, the previous session, Lua VM, presentation and queued inputs return. Saving never replaces a
generation.

### Start, stop, suspend and resume

- Starting a running game and stopping a stopped one are successful no-ops. Frames advance only while the
  game runs.
- Stopping clears queued host inputs and cancels transient runtime work.
- Only minimizing or going to the background suspends the host. Losing focus does not.
- `HostInputRouter::route()` turns those events into `SuspendHostAction` or `ResumeHostAction`.
  `Engine::Impl::handle_events()` applies them through `GameHost::suspend_host()` and `resume_host()`, and
  pauses or resumes audio.
- On Android, `Engine::Impl::tick()` also suspends when the drawing surface is not ready. `suspend_host()`
  returns true only for the first of the two, so a one-time reaction must cover both callers. There is no hook
  for the player program.
- Repeated suspend or resume notifications do nothing. The first frame after a resume adds no time.

### Backend reset

`begin_backend_reset()` advances the backend generation, drops queued results, ends active presentation work
and blocks dispatch and loading. `finish_backend_reset()` rebuilds from the current publication and can be
retried after a failure.

### Shutdown

1. Stop and drain jobs. Native code may wait for them. Web must not block: it does one step and continues from
   the browser event loop.
2. Shut down devtools, captures and `GameHost`, which destroys the game and flushes the profile.
3. Clear Layouts, Stages and world resources, then shut down the UI.
4. Shut down audio, scripts, renderer and platform, in that order.

Shutdown is safe after a partial initialization, and repeating it does nothing.

## Boundaries

The contract headers must not include SDL, bgfx, RmlUi, miniaudio, ImGui, Lua, JSON or editor transport
types, apart from forward declarations. The owner of a backend turns its failures into `core::Diagnostics`
first. `HostFrameStage` names the order of a frame for diagnostics. It must not make lower libraries aware of
a backend.

## Behavior and its tests

A refactor may move these tests but must keep what they check.

| Behavior | Tests |
| --- | --- |
| A failed or partial initialization shuts down cleanly | `tests/host/host_characterization_tests.cpp`, `tests/script/script_runtime_tests.cpp` |
| A failed game creation leaves no UI or presentation binding | `tests/script/compiled_runtime_tests.cpp`, `tests/host/game_host_tests.cpp` |
| Load, reset, reload and shutdown order, and generations | `tests/host/game_host_tests.cpp` |
| UI and presentation get the same publication | `tests/script/typed_runtime_session_*_tests.cpp`, `tests/host/game_host_tests.cpp` |
| Nested dispatch is rejected and completions arrive later | `tests/script/typed_runtime_session_*_tests.cpp`, `tests/script/runtime_audio_adapter_tests.cpp`, `tests/core/presentation_coordinator_tests.cpp` |
| Input order, actions, touch and focus | `tests/host/host_input_router_tests.cpp` |
| Mounted Layout identity, order and policy | `tests/ui/runtime_layout_manager_tests.cpp`, `tests/host/layout_realizer_tests.cpp` |
| An RmlUi reload keeps the mounted state | `tests/ui/runtime_ui_lifecycle_integration_tests.cpp` |
| Resize, suspend and resume cause no clock jump | `tests/core/runtime_clock_tests.cpp` |
| Resetting an unloaded preview changes nothing | `tests/host/host_characterization_tests.cpp` |
| Loaded games and sandbox demos are captured separately | the `noveltea_*_readback_capture` tests in `tests/CMakeLists.txt` |
