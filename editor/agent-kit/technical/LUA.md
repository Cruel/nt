# NovelTea Lua Authoring Reference

Use this reference when writing NovelTea Script Modules or Layout Lua. It covers NovelTea's dialect, sandbox, VM separation, lifecycle, yielding, and capability-profile behavior.

For exact public function signatures, argument domains, return conventions, capability groups, profile matrices, and internal-helper classifications, see the generated [`reference/lua-api.md`](../reference/lua-api.md) and LuaLS type stubs in [`types/noveltea.lua`](../types/noveltea.lua). For Stage Controller and modal Stage Activity modules, see [`technical/STAGE_CONTROLLERS.md`](STAGE_CONTROLLERS.md) and [`reference/stage-controller-api.md`](../reference/stage-controller-api.md).

NovelTea uses separate Lua VMs for gameplay Script Modules and frontend/RmlUi Layout Lua. Each gameplay session receives a fresh Project VM and executes the Project's selected Bootstrap Module there. Layout Lua runs in the stable frontend VM instead, so Project-bootstrap globals are not visible to Layout scripts. The frontend VM executes NovelTea's engine-owned `system:/scripts/bootstrap.lua` during engine initialization; standard `Layout.*` helpers are therefore available to Layout Lua without importing an engine script. Engine/runtime capabilities remain native bindings.

## Runtime profile

NovelTea requires **Lua 5.5.0 exactly**. Authoring compatibility is defined by NovelTea's runtime bindings and sandbox, not by whatever Lua version happens to be installed on the authoring machine.

The normal authored runtime opens only these Lua libraries:

```text
base
coroutine
table
string
math
utf8
```

The following normal Lua facilities are deliberately unavailable:

```text
io
debug
package
require
dofile
loadfile
```

NovelTea provides only the restricted calendar subset `os.time`, `os.date`, and `os.difftime`. It does not expose environment access, process control, filesystem mutation, temporary files, locale mutation, `os.clock`, or other standard OS facilities. These calendar functions use NovelTea's injectable wall-clock provider, so gameplay and Layout Lua observe the same host/frozen clock without changing process-global timezone state.

There is no filesystem/module-loader escape hatch through NovelTea APIs. `print(...)` is replaced by NovelTea's host logger and writes a `[lua]` diagnostic line rather than targeting a browser console or terminal abstraction owned by the game.

The base-library `load` function exists in the normal runtime. Focused preview environments replace it with an environment-bound version: loaded code stays in that candidate environment and an explicit foreign environment is rejected. Do not build game behavior around sharing globals between focused-preview candidates.

`math.random` and `math.randomseed` are replaced when runtime capabilities are active. They use NovelTea's saved deterministic session generator rather than Lua's independent default generator. `math.randomseed(seed)` accepts the single non-negative NovelTea seed; `math.random()` and its one-/two-bound integer forms delegate to `noveltea.random`.

The `coroutine` library being present does **not** mean every authored invocation may yield. Yield authority is an engine-selected execution-context rule described below.

## Source ownership and execution

A `.lua` file does not execute merely because it exists in the project. Lua source participates only through an explicitly owned Script Module, Layout Lua source, expression/effect/instruction reference, or another documented invocation site. The Project names one Bootstrap Module by stable Script Module ID.

Script Modules do not autorun. A fresh Project VM synchronously imports only the configured Bootstrap Module; that module may explicitly import other modules by stable ID, and module initialization must finish without yielding before the initial Room/Scene/Dialogue flow begins. Imports are cached once per VM and missing modules/exports, cycles, or failed initialization are hard errors.

Bootstrap can register Room and Stage lifecycle handlers with `hooks.register(target_kind, hook_kind, selector, module_id, export_name)`. Supported selectors are an exact record identity, a trailing qualified-prefix wildcard such as `chapter.*`, or catchall `*`. Resolution is exact, then longest matching qualified prefix, then catchall. Direct Room mappings and Bootstrap registrations share one registry; duplicate mappings for the same hook kind and selector fail. Before On Game Ready, NovelTea imports all referenced handler modules, validates the named exports as functions, and freezes the registry. Later code cannot mutate it.

A loaded Script Module can opt into **On Game Ready** by exporting `on_ready = function() ... end`. NovelTea runs these handlers after authoritative state exists on initial session creation, reset, and successful restoration. Imported dependencies run first; otherwise handlers use stable Script Module ID order. On Game Ready is synchronous, query-only, and cannot initialize a previously unloaded module. It may inspect authoritative gameplay state and rebuild transient/module-local Lua state, but gameplay mutations and yielding fail. There is no separate effectful New Game Hook.

`import` is a **Script Module environment helper**, not a gameplay-VM global. Sharing one gameplay VM does not make it available to Scene Lua or other independently owned Lua snippets. Hook registration is narrower still: `hooks.register` succeeds only during the bootstrap phase, including module initialization reached synchronously from Bootstrap, and the registry is frozen before On Game Ready.

| Lua site                                                   | `import('module-id')`                                                                              | `hooks.register(...)`                              |
| ---------------------------------------------------------- | -------------------------------------------------------------------------------------------------- | -------------------------------------------------- |
| Bootstrap / module initialization reached during Bootstrap | Available; first import may initialize the target module.                                          | Available during the bootstrap phase.              |
| Later ordinary Script Module export or Room-hook handler   | Available in that module's environment.                                                            | Rejected because bootstrap registration has ended. |
| `on_ready` export                                          | Available only for modules already loaded before On Game Ready; it cannot initialize a new module. | Rejected; the registry is frozen.                  |
| Scene expression, effect, or `run-lua` Event               | Not available.                                                                                     | Registration is rejected outside Bootstrap.        |
| Layout Lua / RML event Lua                                 | Not available; Layout code runs in the separate frontend VM.                                       | Not available as a gameplay hook registry.         |

A Script Module may validly be both imported by another module and named as a Room-hook handler; those are independent references to the same module identity, not conflicting roles. Scene Lua cannot directly reuse a Script Module export through `import`. Put durable coordination in typed gameplay state/APIs rather than copying a module value into a global: Project globals are transient and are rebuilt, not restored, across save/load and session replacement.

Conditions and text expressions are synchronous. Effect/explicit script instructions can yield only when their authored invocation is declared yield-capable and the engine admits the corresponding capability profile.

Lua VM/coroutine state is not save-game state. Do not use globals as durable game variables. Persist game state through NovelTea Variables, Properties, desired presentation/audio state, and the typed runtime APIs listed in [`reference/lua-api.md`](../reference/lua-api.md).

## IDs and result conventions

Unless a signature explicitly says otherwise, an `*_id` argument is the stable ID from the corresponding NovelTea record or nested authored object. Pass IDs, not display labels, editor names, file paths, resource URLs, array positions, or generic JSON objects.

Nested IDs are also stable authoring identities: Room exit IDs, slot-claim placement IDs, Input Region IDs, map location/connection IDs, Character pose/expression/idle IDs, and similar arguments must come from the owning record's authored IDs.

Several presentation APIs also accept an author-chosen stable `instance` ID. Reusing the same owner + instance identifies the same desired record for replace/query/clear behavior. Treat these as semantic IDs, not transient counters.

Most typed NovelTea calls return `(ok, err)` for mutations or `(value, err)` for queries (with `nil, nil` for legitimate absence where supported). Key exceptions:

- `Game.prop` and `noveltea.properties.get*` return `(value, present, err)` so an explicitly present `nil` value is distinguishable from an unset Property.
- `noveltea.presentation.play_video` and `play_video_and_wait` return `(ok, err, outcome)` where `outcome` is `'completed'`, `'skipped'`, `'stopped'`, `'replaced'`, `'cancelled'`, `'failed'`, or `'started'` with `wait = false`. Playback failure surfaces a warning diagnostic and resolves the caller safely without faulting the session.
- `Game.ui.*` and `Game.shell.*` are Layout-event helpers returning plain success booleans (or a direct state table for `Game.shell.state()`).

Runtime scalar values accepted by Property setters are exactly `nil`, boolean, finite number/integer, or string. Tables/functions/userdata are not generic persisted runtime values.

## Invocation capability profiles

NovelTea selects capabilities from the invocation site. Code must not assume that every globally visible function is authorized in every context.

The nine non-controller `RuntimeCapabilityProfile` values (`GameplayScript`, `OnGameReady`, `SynchronousExpression`, `RoomComposition`, `GameplayLayoutEvent`, `ActivityLayoutEvent`, `ShellLayoutEvent`, `StaticLayoutInitialization`, and internal `Tooling`) and their exact query/command groups are enumerated in [`reference/lua-api.md#invocation-capability-profiles`](../reference/lua-api.md#invocation-capability-profiles).

A function can therefore exist in the Lua table but fail because the current invocation does not possess that capability, because its capability generation is stale, or because the target is not currently valid. Handle returned errors instead of using API presence as an authority check.

- Gameplay Layout events (`GameplayLayoutEvent`) can mutate Player Profile state only while the callback-local `LayoutProfileWriteScope` lease is active.
- `StaticLayoutInitialization` forbids `coroutine`, `os`, `hooks`, `string.dump`, and `collectgarbage`, and enforces a strict instruction budget.
- `Tooling` is an engine/editor-owned profile; do not depend on it in shipped game code.

## Reading the generated API

Look up the call in [the Lua reference](../reference/lua-api.md). The Profiles column lists when a
call is allowed. A function can exist in the VM and still reject an unauthorized call. The
Script Modules and Bootstrap section documents the separate rules for `import` and `hooks.register`.

For table parameters, use the named type in that reference or [the LuaLS stubs](../types/noveltea.lua).
A trailing `?` marks an optional key. Use Lua field names exactly. For example, a Stage node address
is `{terminal = {"rain"}}` or, inside a mounted Composition,
`{composition_instances = {{"house"}}, terminal = {"lamp"}}`. Pass this address separately from
the slot and the `ModelCommand` options to `noveltea.models.command`.

## Key behavioral rules

- **Deferred requests vs. immediate reads:** Character/Interactable `set_location`, `noveltea.layouts.mount`, `noveltea.stages.mount`, and similar request-style mutations report whether the command was accepted into the ordered runtime command batch, not synchronous settlement. Observe authoritative results from a later runtime invocation/continuation after the command-drain boundary.
- **Identity references do not capture authority:** `noveltea.project.{room,character,interactable,feature}` return typed identity references that store only semantic kind and stable ID(s). Every method call revalidates through the active capability set.
- **Zero-based indices:** `Game.choose` and `Game.navigate` use zero-based indices despite ordinary Lua sequence conventions.
- **Owner-qualified Features and Inventories:** Feature IDs are always qualified by `owner_kind` (`room` or `interactable`) and `owner_id`. Inventory membership is derived from Interactable `location`.
- **Presentation owner selector:** Scoped presentation, Layout, and Stage mount calls accept `{ owner = "scene" | "session" | "current-room" | "room", room = "room-id" }` and default to `current-room` (except `audio.set_loop`/`clear_*`/`state` and `audio.*_filter`, which default to `session`; and `play_video`, which defaults to `scene`).
- **Cameras, transforms and lenses:** `noveltea.stages.get_camera`, `get_transform` and `get_camera_lens` read the last published Stage, not an easing in progress or a change still queued. `set_camera`, `set_transform` and `set_camera_lens` save at once and can ease with `duration_ms`. Their `_and_wait` forms need a script that may yield. They take a mount selector: `{owner = "invocation" | "active-room" | "runtime-session", slot_id = "court"}` or `{owner = "continuous", stage_id = "court"}`, which differs from the presentation owner selector above. Rotations are YXZ degrees.
- **Stage and Room resolution drafts:** `RoomComposition` hooks mutate only the admitted draft for derived visibility, transform, Camera lens, Camera Selection, Light, Composition Inputs, and humanoid intent. Derived values are recomputed and never persisted. Set both branches of conditional visibility so repeated resolution is independent of prior draft state.
- **Layout Mount context and State Slots:** `Game.mount_context()` returns the exact occurrence handle only during a realized Layout event. Persisted `null` uses `mount.null`. State Slots belong to the engine and expire with their scope (`visit`, `room`, `flow`, `session`); signals and Slot mutations carrying a retired occurrence token are rejected as stale.
- **Managed localization lowering:** Direct `Text.tr`, `Text.msg`, `Text.plural`, and `Text.select` calls are lowered at compile time to internal `Text.__message`. `Text.msg_ref` accepts only opaque typed Message references and rejects arbitrary strings.
- **Internal helpers:** Do not author against underscore-prefixed helpers (`audio._play`, `audio._stop`, `noveltea.stages._set_inputs`, `noveltea.stages._set_camera`, `noveltea.stages._set_transform`, `noveltea.stages._set_camera_lens`, `noveltea.presentation._play_motion`, `noveltea.presentation._play_video`, `noveltea.presentation._last_video_outcome`, `noveltea.presentation._last_playback_wait_outcome`, `noveltea.presentation._attach_stage_playback_wrappers`), `Text.__message`, or `__noveltea_traceback`. They are classified in [`reference/lua-api.md#internal-helpers`](../reference/lua-api.md#internal-helpers).

## Yielding rules

Only an engine-issued yield-capable `GameplayScript` invocation may remain suspended. Synchronous expressions, startup execution, focused preview execution, Room resolution, `OnGameReady`, `StaticLayoutInitialization`, gameplay Layout events, and shell Layout events must complete synchronously.

A direct `coroutine.yield()` in a non-yielding invocation is invalid even though the coroutine library is available. Prefer engine-defined yielding APIs (`audio.play_and_wait`, `audio.stop_and_wait`, `noveltea.presentation.play_motion_and_wait`, `noveltea.presentation.play_video_and_wait`, `noveltea.stages.set_camera_and_wait`) so suspension is correlated with an engine operation.

Suspended Lua VM state itself is not serialized. Engine-defined waits are the only suspension mechanisms that can participate in runtime flow/save rules.

## Focused preview differences

Focused authoring preview runs candidate code in an isolated environment with its own `_G` and cloned standard/API tables. Failed/superseded candidates are destroyed. Global or nested-table mutations therefore do not leak into a later preview candidate.

Focused preview also admits only the query/mutation subset the editor can safely realize. A call that works in a full gameplay Script may correctly fail in focused preview because the candidate was not granted that authority. Write authored behavior against the documented invocation contract, not against incidental preview internals.

## Do not assume

- No unrestricted `os`, `io`, `debug`, `package`, `require`, `dofile`, or `loadfile`; only `os.time`, `os.date`, and `os.difftime` are exposed from the OS library.
- No arbitrary filesystem paths, renderer/audio backend handles, generic project JSON, or save JSON.
- No implicit Script Module autorun.
- No arbitrary yielding just because `coroutine` exists.
- No future/legacy `Game.*` or `noveltea.*` names beyond those in `reference/lua-api.md`.
- No raw-path audio APIs, deleted audio aliases such as `audio.play_sfx`/`audio.play_track`, or generic bus-control compatibility layer.
- No reliance on Lua globals as persistent save state.
- No assumption that a syntactically valid stable ID is currently authorized or enabled.

When a runtime API call fails, propagate or handle its returned diagnostic rather than silently substituting a guessed compatibility behavior.
