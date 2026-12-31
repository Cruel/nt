# Lua Scripting

## Owns / does not own

Owns the Lua virtual machine and the bindings between Lua and the runtime: sandbox, module loading,
hooks, coroutines, value conversion and script errors. CMake target: `noveltea_script_lua`.

Does not own:

- **What a gameplay call does:** the [runtime session](OVERVIEW.md). Bindings check arguments and
  forward the call.
- **The list of functions, arguments and permissions:** `engine/contracts/lua-api.json` and
  `engine/contracts/stage-controller-api.json`.
- **Author documentation:** `editor/agent-kit/technical/LUA.md` and
  `editor/agent-kit/technical/STAGE_CONTROLLERS.md`.
- **`Game.ui`, `Game.shell` and Layout event binding:** [runtime UI](../ui/OVERVIEW.md).
- **When Stage Controller callbacks run:** `engine/src/host/stage_controller_host.cpp`.

## How it works

`ScriptRuntime` owns one Lua VM. There are two kinds:

- **Project VM:** gameplay scripts. `GameHost` creates a new one for every new game, reset, load and
  rollback.
- **Frontend VM:** Layout scripts. It is created by the engine and survives those changes.

A gameplay call works like this:

1. The runtime calls `ScriptInvocationPort` with a script, a handle and a `RuntimeCapabilitySet`. The
   engine chose its profile.
2. `ScriptRuntime` attaches that set for the duration of the call and runs the chunk or function.
3. A binding converts arguments to typed values and calls the capability set, which checks the profile
   and generation.
4. The result returns to Lua as values, or as `nil` or `false` with an error.
5. If the script waits, the coroutine is kept under its handle. The runtime resumes or cancels it with
   the same handle and profile. The path back from a finished sound or effect is in
   [Completion](PRESENTATION_FEATURE_ROUTE.md#4-completion).

At startup, all project Lua is compiled without running it. Then modules load, the Bootstrap Module
runs, and the hook registry is frozen.

## Main files

In `engine/src/script/lua/`:

- `script_runtime.cpp`: VM, sandbox, modules, hooks, invoke and resume, `Text` and `Data`
- `bind_typed_script_host.cpp`: definitions, Properties, profile, Characters, Interactables,
  navigation, Flow, notifications
- `bind_runtime_capabilities.cpp`: Rooms, Stages, Layouts, models, presentation, audio, Map, random,
  text log, rollback, `Game`
- `bind_stage_controller.cpp`: the Stage Controller `ctx` and handles
- `bind_noveltea.cpp`: logging and `Debug`
- `bind_wall_clock.cpp`: the allowed `os` functions
- `lua_binding_helpers.hpp`: shared argument and error helpers

Elsewhere:

- `engine/include/noveltea/script/script_runtime.hpp`: public class
- `engine/include/noveltea/runtime/runtime_ports.hpp`: the port it implements
- `engine/include/noveltea/runtime/runtime_capabilities.hpp`: `describe()` lists what each profile may
  do; `engine/src/runtime/runtime_capabilities.cpp` holds the checked calls

## Common changes

### Add a gameplay function

1. Describe it in `engine/contracts/lua-api.json`: arguments, results, profiles, and whether it
   yields.
2. Add the operation to `RuntimeCommandGateway`
   (`engine/include/noveltea/runtime/runtime_command_gateway.hpp` and
   `engine/src/runtime/runtime_command_gateway.cpp`). If it cannot run immediately, add a
   [deferred command](../architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md#mutations).
3. Expose it in `runtime_capabilities.hpp` and `.cpp` under a capability group, such as `Character`.
   Every profile with that group gets the function. Query groups and command
   groups are separate, so a query does not grant commands.
4. Bind it in one of the two binding files above. If you add a new table, also remove it in the
   matching `clear_` function there.
5. Extend `tests/script/script_runtime_tests.cpp`, including a denied profile and a bad argument. Test
   its game effect in `tests/script/typed_runtime_session_*_tests.cpp`.
6. Update `editor/agent-kit/technical/LUA.md` only if authors need a rule the contract cannot express.

For a visual or audio request, also follow the
[presentation route](PRESENTATION_FEATURE_ROUTE.md).

A new gameplay function that targets a mounted Stage takes a `mount` table. Parse it with
`parse_stage_mount_selector()` and resolve it with `RuntimeCommandGateway::resolve_stage_mount()`, so that
[every function reaches the same mounts](LUA_BINDING_REFERENCE.md#reading-a-mounted-stage).
[Setters](LUA_BINDING_REFERENCE.md#changing-a-mounted-stage) queue a command.

### Change what a kind of script may do

Permissions are given per group, not per function, with separate query and command groups. See
[the profiles](../architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md#profiles) for their purpose.

1. Change the groups in `describe()`, `engine/include/noveltea/runtime/runtime_capabilities.hpp`.
2. Change `profiles`, and `profiles` on each affected function, in `engine/contracts/lua-api.json`.
   `tests/script/script_runtime_tests.cpp` compares the two.
3. If a Layout has the wrong profile, `GameHost` picks it from the Layout's owner in
   `engine/src/host/game_host.cpp`.

### Change an allowed `os` function or date format

Edit `bind_wall_clock.cpp` and `wall_clock.cpp`. Test in `tests/script/script_runtime_tests.cpp`.

### Add a Stage Controller function

Change `engine/contracts/stage-controller-api.json`, `bind_stage_controller.cpp`, and
`stage_controller_context.hpp`, passing new data from `engine/src/host/stage_controller_host.cpp`.
Test in `tests/host/stage_controller_contract_tests.cpp`.

### Inject a disposable Stage impulse

`node:inject_impulse({u, v, radius, strength, dirX?, dirY?, dirZ?, flags?})` queues a UV impulse on
a Simulation Surface. `node:kick_spring({property, parameter?}, impulse, driverIndex?)` kicks
matching ReactiveSpring drivers (`driverIndex` is 1-based). `node:emit_burst(count)` queues a
disposable exact-count burst (`[1, maxParticles]`) on a Particle Emitter without rearming
`oneShot`, working while `emitting` is `false`. All three stay inside the controller's ownership
and Composition scope, are never saved or replayed, and discard on Load, Rollback, scrub, remount
and Semantic Skip.

`noveltea.stages.set_parameters` accepts `particleEmitter.rateScale` and
`particleEmitter.speedScale` (`[0, 16]`). `noveltea.stages.set_particle_emitting` and
`noveltea.stage_presentation.set_particle_emitting` set or clear (`nil`) emitting on public
Stage-owned emitters; omitting the value fails.

### Add a Room hook kind

1. Add it to `ProjectHookKind` in `engine/include/noveltea/runtime/runtime_ports.hpp`.
2. In `script_runtime.cpp`, update `parse_project_hook_kind()`, `project_hook_kind()` and
   `hook_capability_profile()`.
3. Call it from `engine/src/runtime/runtime_executor_room.cpp`.
4. If Rooms can declare it directly, add it to `RoomScriptHookKind` in
   `engine/include/noveltea/core/compiled_project.hpp` and to
   `editor/src/shared/project-schema/authoring-rooms.ts`, then follow compiler errors and the
   [Room](../engine/ROOM.md) reference.
5. Update `engine/contracts/lua-api.json` and `tests/script/typed_room_execution_tests.cpp`.

## Rules

- Lua is the only scripting language. Do not add JavaScript or compatibility aliases.
- The sandbox has no file, process, package or debug access. Only listed `os` functions exist.
- Never store session, renderer, audio or platform pointers in a Lua closure.
- Never accept file paths or raw JSON where a compiled ID or typed value exists.
- Check arguments before changing anything. Return errors as values; no C++ exception may escape.
- Conditions, text, Room composition and other synchronous calls cannot yield or change the game.
- Lua state is never saved. Rebuild it in On Game Ready.
- Lua callbacks never call `dispatch()`. Their work is queued.

## Testing

- `noveltea_script_lua_tests`: VM, bindings, permissions, sessions (`tests/script/`)
- `noveltea_host_tests`: Stage Controllers, candidate replacement (`tests/host/`)
- `noveltea_ui_tests`: `Game.ui`, `Game.shell`, Layout events

Commands are in [Build and Verify](../build/BUILD_AND_VERIFY.md).

## Read more

- [Lua binding behavior](LUA_BINDING_REFERENCE.md): translated text, hooks, wall clock, JSON data,
  preview, controller batches, Composition Input changes
- [Execution and capabilities](../architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md): what each
  profile is for
- [Audio playback](AUDIO_PLAYBACK.md) and [Cinematic playback](CINEMATIC_PLAYBACK.md): behavior behind
  those calls
- [Stage playback controls](../engine/ANIMATION.md#stage-playback-controls): playback handles
- [Script Modules](../engine/SCRIPT_MODULE.md): the authored record
- [Developer debugging](DEVELOPER_DEBUGGING.md): where `Debug` and `print` output goes
