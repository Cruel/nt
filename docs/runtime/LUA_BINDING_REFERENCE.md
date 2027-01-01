# Lua Binding Behavior

Rules behind the Lua API that `engine/contracts/lua-api.json` does not express. Open only the section
you need. The [Lua guide](LUA_RUNTIME.md) shows where the code is.

## Translated text

`Text.tr`, `Text.msg`, `Text.plural` and `Text.select` are managed calls. The native compiler finds
them in the source and replaces them with `Text.__message(id, args)`. Code:
`tools/project_authoring/source_analysis.cpp`,
`tools/project_authoring/native_authoring_messages.cpp`.

- Only direct calls with literal text, keys, cases and metadata are recognized. Aliases and built-up
  strings are not. Tools never run Lua to find messages.
- `Text.plural` accepts CLDR categories, `Text.select` accepts exact strings, and both need `other`.
- `Text.__message` is internal. Do not document it for authors.
- Argument tables hold runtime values only. Literal argument names are checked against the Message.
- `MessageRealizer` does all formatting. Lua has no locale logic.
- The result is captured when the text is shown. It does not update when a value changes later.
- `Text.msg_ref` accepts only a Message value read from a typed Property. A plain string is rejected,
  even if it is a valid key.
- Focused Room preview replaces the same calls with a small local version, because it has no Compiled
  Project.

## Hooks

Room hooks come from the compiled Room and from `hooks.register()` in the Bootstrap Module. The
registry is completed and frozen before On Game Ready. Nothing can be added later.

- Freezing rejects duplicates, unknown kinds, bad wildcards, missing modules or exports, and exports
  that are not functions.
- The winner is the exact Room, then the longest matching prefix, then the catch-all.
- On Game Ready is read-only. It also runs after reset and load. If it fails, the candidate is rejected
  with `runtime.on_game_ready_failed`.

## Environments

A `ScriptRuntime` can hold isolated environments beside its global one.

- **Stage Controllers** get their own import cache for each environment, including helper modules.
  Replacing the project destroys them. They run only through the guarded controller path.
- **Focused preview** candidates get their own globals and standard tables. A failed candidate leaves
  nothing behind. Reads are limited to the data prepared for that preview; anything else fails.
  Computed code and generated RML are not analyzed. Code:
  `engine/src/host/focused_preview_presenter.cpp`.

## Stage Controller batches

Gameplay commands from an ambient callback run as one all-or-nothing batch.

- Commands see the results of earlier commands in the batch. The results must be the same when the
  batch is dispatched.
- The state from before the batch is kept until required assets are ready. Failure restores it.
- A Room change can be refused by its guard. That rejects the batch without running the ordinary
  rejection program.
- External services and Layout fades are not available during a Room change started by a controller.
- Accepted batches are recorded while recording is on. A batch still waiting for assets is not
  recorded yet, and a rejected one never is.
- During replay, recorded batches are submitted in order, repeats and gaps are rejected, and commands
  from live callbacks are discarded.

## Moving an Interactable off-screen

- `canonical_visibility()` uses the committed Camera at the Project's reference resolution. It ignores
  objects in front, the real window shape and renderer-only motion. It returns a revision.
- `move_offscreen()` needs that exact revision, a source that is out of view and an unused Stage Node in
  the target Room. It fails if a mutation or transition is pending. Room and placement change together.
  The destination does not have to be off-screen.

## Handles that are not saved

Playback handles, their callbacks and cursor requests do not survive save, load or rollback. After a
load, find the playback again and register callbacks again. Mounted Stages, durable model commands and
asynchronous cinematics are saved. Changes made in a resolve draft are computed again each time.

## JSON data

`Data.load(id)` reads a registered `data` Asset by ID. It accepts no paths and no other Asset kind.

- It works from the Bootstrap Module onward: data Assets are registered before Bootstrap runs, and the
  file is read during the call. Test it in `tests/script/script_runtime_tests.cpp`.
- Each call returns a new table, so changes never leak.
- JSON null becomes `Data.null`.
- Failures return `nil` and an error.
- Layouts should list the data they load as a dependency, so preview and export include it.
- There is no general JSON encoder or decoder.

## Wall clock

`os.time`, `os.date` and `os.difftime` use the `WallClock` in `ScriptRuntimeConfig`
(`engine/include/noveltea/script/wall_clock.hpp`). Tests can provide a fixed clock. `os.clock` and all
other `os` functions are absent.

- The provider handles time zone and daylight saving. The process time zone is never changed.
- Years are limited to 1–9999. Allowed formats are listed in `bind_wall_clock.cpp`; `%Z` and `%z` are
  not among them. Bad input raises a Lua error.
- Wall time is not game state. Pause, reset and load do not affect it. Tests that compare text should
  use numeric formats.

## Logging

`Debug.info`, `Debug.warn` and `Debug.error` never change gameplay, throw or yield. `print` writes to
the host log and, in developer builds, also to the Console. Tables are summarized, not walked. In
player builds the functions exist and do nothing. New VMs inherit the same Console.

## Return values

- Commands return `ok, error`.
- Queries return `value, error`. `nil, nil` means "nothing there".
- `Game.prop` and `noveltea.properties.get*` return `value, present, error`.
- `play_video*` returns `ok, error, outcome`, plus a handle when `wait=false`.
- `Game.ui` and `Game.shell` functions return booleans, or a table for `Game.shell.state()`.

## Composition Input changes

- **Saved:** `noveltea.stages.set_inputs` and `set_inputs_and_wait` queue `SetCompositionInputsCommand`.
  They follow the Scene rules for [easing](../engine/SCENE.md#easing-composition-inputs), takeover, Skip
  and saving. `composition_input_change.cpp` checks and applies a change for both.
- **Order:** each picture change publishes one easing. The commands after it stay queued, and hold the
  Flow, until it is published (`deferred_command_held()`).
- **Waiting:** the command carries the suspended script. Any path that drops the command must release the
  script, so use `discard_deferred_commands()` instead of clearing the queue.
- **Resolve hooks:** `noveltea.stage_presentation.set_inputs` writes the draft only. The Room layer applies
  over the Stage layer, both over the mount value and under the saved override.
- **Ranges:** a value outside the range of a parameter that it reaches is rejected. `min` and `max` of an
  input are Editor hints and are not checked.

## Reading a mounted Stage

`noveltea.stages.get_camera(mount, output?)`, `get_transform(mount, path)` and
`get_camera_lens(mount, path)` read the latest committed publication:

```lua
local main = {owner = 'active-room', slot_id = 'main'}
local camera = noveltea.stages.get_camera(main) -- 'rig/close'
local lens = noveltea.stages.get_camera_lens(main, camera) -- {fov_deg = 28}
```

- **Mount:** `owner` is `invocation`, `active-room` or `runtime-session` with exactly `slot_id`, or
  `continuous` with exactly `stage_id`. Any other field is an error. `invocation` is the innermost
  running Scene or Dialogue, and reaches the mounts that a Scene step with that owner would. A Room slot
  and the continuous Stage behind it are the same mount. An isolated Scene cannot reach the Room's
  continuous Stage.
- **Included:** resolve hooks, saved overrides, every Camera Selection layer, and the inherited Camera
  offset in `position`. An easing shows its destination from the start.
- **Left out:** queued commands, easing progress, ambient motion, Controllers and Reactive Drivers.
- **Paths:** slash-separated public Node IDs. A Node inside a Composition is private.
- **Angles:** `rotation_deg` has one canonical YXZ form. `x` is from -90 to 90, `y` and `z` are at least
  -180 and less than 180. When `x` is ±90, `z` is 0. It can differ from the authored angles, but not in
  orientation. Writing angles and reading them back gives the same bits on every platform
  (`euler_yxz_degrees`, `canonical_euler_yxz_degrees`).
- **Results:** a new table or string, or `nil` and an error. A lens has only the field that its projection
  uses.

`set_inputs`, `set_light` and the other earlier functions still take a Stage ID instead of a mount.

## Changing a mounted Stage

`noveltea.stages.set_camera(mount, camera_path, options?)`, `set_transform(mount, path, patch, options?)`
and `set_camera_lens(mount, path, patch, options?)` save the same changes as the
[Scene steps](../engine/SCENE.md). They take the mount of [the queries](#reading-a-mounted-stage):

```lua
local main = {owner = 'active-room', slot_id = 'main'}
noveltea.stages.set_camera(main, 'rig/close', {selection_owner = 'active-room', duration_ms = 800})
noveltea.stages.set_transform_and_wait(main, 'rig/close',
    {look_at = {node = 'judge'}, lens = {fov_deg = 28}}, {duration_ms = 500, easing = 'ease-out'})
noveltea.stages.set_camera_lens(main, 'rig/close', nil, {clear = true})
```

- **Timing:** `duration_ms` (default 0, instant), `easing`, `clock` and `skippable`.
- **Clearing:** `set_camera` and `set_camera_lens` need `nil` with `clear = true`. `set_transform` takes
  `reset = true` and a dense `clear` array of `position`, `rotation`, `scale` and `lens`. `reset` leaves
  the lens alone. A `nil` alone never clears, and unknown options are errors.
- **Selection owner:** `selection_owner` is `invocation`, `active-room`, `continuous` or
  `runtime-session`, and does not depend on the owner of the mount. It defaults to the running Scene or
  Dialogue. Outside of both it is required.
- **Order:** changes join the command queue. Each one is checked after the changes queued before it, and
  its target is checked again when it runs. An easing starts from the published picture, so it waits until
  earlier changes are published (`deferred_command_held()`).
- **Waiting:** the `_and_wait` forms need a yield-capable gameplay script. They return at once when nothing
  eases: an instant or equal change, a covered Camera Selection, or an output that nothing shows. Otherwise
  the script resumes once, when the easing completes, is skipped or is replaced. A refused picture or the
  end of the owner cancels it.
- **Implementation:** commands run through `RuntimeExecutor::apply_stage_transform()` and
  `apply_stage_camera()`, like Scene steps and Dialogue cues. A command that can suspend a script has a
  `script` field, which `discard_deferred_commands()` releases.
- **Permissions:** gameplay scripts, gameplay Layout events and tools. Stage Controllers have no access.

## Node transforms in resolve hooks

`noveltea.stage_presentation.set_node_transform([slot,] path, patch)` sets local transform channels of one
public Node in the draft:

```lua
draft:set_node_transform('rig/witness', {
    position = {x = 0, y = 0, z = 2},
    rotation_deg = {x = 0, y = 30, z = 0},
})
```

- A Stage hook leaves out `slot`. A Room hook names it. Without it, the path must match one Node in the
  draft.
- Each vector needs `x`, `y` and `z`. A Canvas Node needs zero `x` and `y` in `rotation_deg`.
- On a World Stage, `look_at` replaces `rotation_deg`. It takes `world_point`, or `node` as a path on the
  same Stage with an optional `offset`, and an optional `up`. For example:
  `look_at = {node = 'judge', offset = {x = 0, y = 1.6, z = 0}}`.
- An aim reads the draft at that call, so later draft changes do not turn it. A draft does not know saved
  overrides or the inherited Camera offset. The other rules match
  [Scene aims](../engine/SCENE.md#aiming-with-lookat).
- The Room layer applies over the Stage layer, one channel at a time. A saved override wins over both.
- Any other field or argument is rejected, including timing, waiting and ownership. A rejected call
  changes nothing. `set_node_position` sets only the position and always takes the slot.

## Camera lenses in resolve hooks

`noveltea.stage_presentation.set_camera_lens([slot,] path, patch)` sets the lens of one public Camera Node in
the draft, for example `draft:set_camera_lens('rig/close', {fov_deg = 28})`.

- The patch holds exactly one of `zoom` (Canvas), `fov_deg` (perspective) or `vertical_size`
  (orthographic), the one that the Camera projection uses. The
  [ranges](../engine/SCENE.md#setting-a-camera-lens) match the Scene step.
- Slots, layers and rejected options work as for node transforms. Without a slot, the path must match one
  Camera in the draft.

## Camera Selection in resolve hooks

`noveltea.stage_presentation.set_camera([slot,] camera_path, options)` chooses the Camera of one
[Stage output](../architecture/SPATIAL_STAGE_CONTRACTS.md#output-names-and-camera-selection).

- A Stage hook leaves out `slot`. A Room hook names it. Without it, the path must match one Camera in the
  draft.
- `options.output` is a viewport ID or a surface name. Without it, the first authored viewport changes.
- Any other option is rejected, including timing, waiting and ownership. A rejected call changes nothing.
