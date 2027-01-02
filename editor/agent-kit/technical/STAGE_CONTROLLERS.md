# Stage Controllers & Modal Stage Activities

Use this guide when authoring a Stage Controller or modal Stage Activity module attached to a Stage Node. For exact callbacks, handle methods, dynamic members, option tables, event payloads, and engine budget constants, see the generated [`reference/stage-controller-api.md`](../reference/stage-controller-api.md) and LuaLS annotations in [`types/noveltea.lua`](../types/noveltea.lua).

For sandbox, Lua 5.5 dialect, and non-controller runtime Lua rules, see [`technical/LUA.md`](LUA.md).

## Isolation and execution budgets

Each mounted controller occurrence runs in its own fresh import closure inside a presentation-owned controller VM. Entry modules and recursively imported helper modules never share state across occurrences or with gameplay Script Modules, and gameplay bootstrap hooks never run in the controller VM.

Every synchronous callback runs under an engine-owned execution budget (1,000,000 instructions / 50 ms per call; see [`reference/stage-controller-api.md#budgets`](../reference/stage-controller-api.md#budgets)) with coroutines disabled. Budget exhaustion is reported even if a protected Lua call tries to catch it. An uncaught error or exhausted budget quarantines only the faulting occurrence; sibling occurrences remain live.

## Ambient vs. Activity authority

NovelTea grants one of two capability profiles per callback:

- **`StageControllerAmbient`** (ordinary mounted controllers): grants gameplay queries and buffers gameplay mutations into one callback-local atomic batch. Durable `commit_*` handle methods are admitted on writable authored nodes. `ctx:finish` and `ctx:cancel` are denied.
- **`StageControllerActivity`** (modal Stage Activities, secondary/background controllers while an Activity is open, preview Controllers, and Replay): grants read-only gameplay queries only. Gameplay mutations and durable `commit_*` methods are denied. Only the primary controller of the mounted modal Activity (or focused-preview Activity) may call `ctx:finish(outcome, payload)` or `ctx:cancel()`.

In both authorities, disposable presentation overrides (transform, visibility, opacity, text, camera, material parameter, light, Compositing/Deformation parameters via `node:set_parameters` / `node:parameter`, model clip/morph/wind, cursor, transient children, `play_sfx`, and the momentary `node:inject_impulse`, `node:kick_spring` and `node:emit_burst`) do not enter the gameplay batch or write `SessionState`. Durable `node:commit_parameters` follows `StageControllerAmbient` batch rules and is rejected in preview, under Activity authority, on transient nodes, and on Composition-expanded nodes.

## Atomic batch rollback and trailing transitions

For `StageControllerAmbient`, buffered gameplay mutations validate against a candidate `SessionState` and the live Stage occurrence registry before publication:

- Reads during the callback always observe the committed state, not earlier buffered writes.
- Any invalid command or callback error discards the entire batch; an earlier Property write cannot commit if a later command fails.
- A batch touching dynamic Stage mounts, Layout mounts, or desired audio retains its full predecessor for mandatory asset-admission rollback.
- At most one trailing `noveltea.navigation.via_exit` or `noveltea.flow.*` transition is allowed per callback; any further authoritative command fails. A false navigation guard rejects the batch without running ordinary navigation rejection programs.
- Awaited audio is unavailable in controllers; non-awaited audio releases only after batch admission.

`ctx:emit_signal(name, payload)` buffers a typed Composition Signal against the controller's own mounted Composition instance (or its innermost containing instance). Read-only callbacks cannot buffer authoritative signals.

## World transforms and aiming

Nodes report and aim in world space, also below scaled or mirrored parents:

```lua
local rig = ctx:root()
local lens, door = rig:node("lens"), rig:node("door")
local muzzle = lens:local_to_world({x = 0, y = 0, z = -1})
local ok, err = lens:look_at(door)        -- or a world point: lens:look_at({x = 0, y = 1, z = 4})
```

- `world_position()` is the pivot in world space. `world_rotation()` is the rotation a Camera on that Node views with.
- `world_to_local` is the inverse of `local_to_world`. It fails when a scale of zero leaves no inverse.
- Transforms set earlier in the same callback count. Reactive Driver output does not.
- `look_at(target, up)` turns the Node once, on World Stages only. Call it each update to follow a target. A failed
  aim returns `nil` and a code, and keeps the rotation.
- A Camera looks from its local origin, not its pivot. For exact framing, put an orbit pivot on a parent Node and keep the
  Camera's own pivot at zero.

## Raycasts

`ctx:raycast(origin, direction, options)` returns the nearest Collider hit on the controller's own mounted Stage, or `nil` for a miss. An invalid call returns `nil` and an error.

```lua
local hit, err = ctx:raycast({x = 0, y = 1, z = 0}, {x = 1, y = 0, z = 0}, {
    max_distance = 10,
    layers = 1,
    exclude = ctx:root():collider_identity("body"),
})
if hit then
    if hit.node then hit.node:set_visible(false) end
end
```

- Only `solid` Colliders are hit unless you pass `roles`. Omitting `layers` selects every layer; `0` selects none.
- `hit.node` is present only for a Node in this controller's own subtree, so check it before use.
- Use `hit.identity` as a table key. `node:collider_identity(id)` gives the same key before any query.
- Spatial queries (`raycast`, overlaps, `move_and_slide`, `nearest_valid_position`) see transforms, Collider changes, spawns and destroyed Nodes from earlier in the same callback and the latest committed changes of every Controller on the Stage. In `on_update` and `on_fixed_update`, Controllers run parent-first in Stage order, so changes from a later sibling appear on the next frame. Reactive Driver output does not count.

## Overlaps and trigger zones

`ctx:overlap_point(point, options)`, `ctx:overlap_sphere(center, radius, options)` and `ctx:overlap_box(center, size, options)` return an array of Collider hits on the controller's own mounted Stage, nearest first. Nothing found is an empty array; an invalid call returns `nil` and an error. They find `solid` and `trigger` Colliders unless you pass `roles`.

There are no enter or leave callbacks. Compare the identities of two frames:

```lua
local controller, inside = {}, {}

function controller.on_update(ctx)
    local now = {}
    for _, hit in ipairs(ctx:overlap_sphere(ctx:root():world_position(), 0.4, {roles = "trigger"}) or {}) do
        now[hit.identity] = hit.tag
        if not inside[hit.identity] and hit.tag == "door" then ctx:emit_signal("near-door") end
    end
    inside = now
end

return controller
```

- `distance`, `point` and `normal` describe the Collider point closest to the query's center. `distance` is 0 when the center is inside.
- A `containment` polygon is a filled area for overlaps, but only its boundary for raycasts.
- `overlap_box` takes the full size and follows the Stage axes. Canvas Stages use circles and rectangles.

## Walking with collisions

`ctx:move_and_slide(origin, delta, radius, options)` moves a circle past `solid` Colliders, keeps it inside `containment` polygons and returns where it ends. It does not move a Node. `origin` is in Stage space, so this works as written for a Node whose parents have no transform:

```lua
function controller.on_update(ctx, dt)
    local rig = ctx:root()
    local move, err = ctx:move_and_slide(rig:position(), {x = 0, y = 0, z = -2 * dt}, 0.3, {
        y_min = 0.1,
        y_max = 1.8,
        exclude = rig:collider_identity("body"),
    })
    if move then rig:set_position(move.position) end
end
```

- It moves in XZ on a World Stage (`delta.y` must be 0) and in XY on a Canvas Stage (leave `z` out or 0).
- On a World Stage pass `y_min` and `y_max`, offsets from `origin.y`, for the mover's height. Without them only Colliders at exactly that height count, and a wall that starts at floor level does not block a mover at floor level.
- Exclude the mover's own Colliders, or it starts inside itself. `invalid_start` means it overlaps a solid, or is not inside the containment, and stayed put.
- `contacts` lists the solids and containment edges it met, with the fields of other Collider hits. `blocked` is true if there were any.
- Draw walkable rooms as `containment` polygons. They act as one area, so a mover passes between rooms that overlap or share an edge, but not where they only touch at a corner. A courtyard they surround stays closed. With none selected, only solids block.
- On stacked floors give each `containment` polygon `yMin` and `yMax`. Only polygons spanning the mover's whole height count, and if none does the start is invalid.
- Triggers do not block. Keep solid World shapes upright, or filter them out: a tilted box, capsule, cylinder or polygon returns `spatial.nonplanar_collider`.

When a door or moving obstacle closes around the mover, every move returns `invalid_start`. `ctx:nearest_valid_position(origin, radius, max_distance, options)` finds the nearest place it can start from again:

```lua
if move and move.invalid_start then
    local free, err = ctx:nearest_valid_position(rig:position(), 0.3, 1.5, {y_min = 0.1, y_max = 1.8})
    if free then rig:set_position(free) end
end
```

- Pass the same radius, heights, `layers` and `exclude` as for the move. There is no `max_slides`.
- `max_distance` is required: above 0, up to 1000 on a World Stage or 65536 on a Canvas Stage. Keep it short. The result ignores walls in between, so a long range can put the player behind a locked door.
- `nil` without an error means nothing in range is free. `spatial.query_budget_exceeded` means the search was too large to finish; use simpler or fewer overlapping Colliders.

## Opening doors and temporary barriers

- `node:set_collider_enabled(id, enabled)` and `node:set_collider_layers(id, mask)` change a Collider in this controller's own subtree. `collider_enabled` and `collider_layers` read it back. Hiding a Node does not disable its Colliders.
- A layer mask of 0 is an error except in query options. Shape, role and tag cannot change.
- `ctx:spawn_collider({id = "barrier", shape = "box", size = {x = 2, y = 2, z = 0.2}, position = {x = 0, y = 1, z = 4}})` adds a temporary Collider. Remove it with `node:destroy()`. Spawned Compositions may contain Colliders too.
- None of this is saved. To keep a door open, commit a Property and set the Collider from it in `on_mount`.

## Screen projection and reticles

Output queries convert between the Stage and what one of its outputs shows:

```lua
local p = ctx:world_to_screen(ctx:node("door"):world_position())
local prompt_visible = p and p.inside     -- p.u and p.v run from 0 to 1 across the viewport
local aimed = ctx:pick_at({u = 0.5, v = 0.5})
if aimed and aimed.region == "painting" then ctx:emit_signal("looked-at") end
```

- `options.output` is a viewport ID or Render Surface name of this Stage. Without it the first authored viewport is used.
  A hidden one fails with `spatial.output_hidden`; the query never moves on to another.
- Screen positions are `{x, y}` in reference pixels, as from `ctx:pointer()`, or `{u, v}`. Render Surfaces use their own pixels.
- `world_to_screen` does not clamp, so a prompt can slide off an edge. Behind a World Camera `x`, `y`, `u` and `v` are `nil`,
  so check `in_front` first.
- World Stages have `screen_to_ray`; its `origin` and `direction` fit `raycast`. Canvas Stages have `screen_to_world`. Pass the
  Node's `zpos` and `zzoom` in both Canvas directions when it has parallax.
- `pick_at` tests Input Regions, not Colliders. It needs no pointer and sends no click. It returns `nil` when a blocking
  Layout or another viewport takes the input at that point. A Render Surface hits only where a
  `<nt-camera-feed>` that forwards input shows that pixel.
- Camera moves and lens changes made earlier in the same callback count. During a Camera blend, queries follow the blended
  picture.

## Save, rollback, and teardown

- Disposable handles, transient children, cursor requests, and disposable SFX voices are never saved in `SessionState`. Save File writes and successful continuous Stage retention do not restart mounted controllers.
- Rollback, actual unmount, or session replacement retires disposable handles and stops owned SFX voices even if the restored canonical Stage reuses the same occurrence IDs. A fresh controller environment mounts after rollback settles.
- Retained Lua handles (`root`, `node`, `model_node`) are revalidated on every access; handle methods fail cleanly after retirement or destruction.
- Controller callbacks are suspended while speculative Room state or presentation admission is pending.
- Focus loss, UI admission loss, gameplay pause (for gameplay-clock controllers), unmount, and fault quarantine release pointer captures and remove cursor eligibility.

## Resource allowlists and transient budgets

Resource-creating or resource-referencing controller calls must stay within the owning occurrence's declared or statically inferred dependency allowlist; being present elsewhere in the Project or package is not enough:

- `ctx:spawn_model`, `ctx:spawn_sprite`, `ctx:spawn_mesh`, `ctx:spawn_text`, and `ctx:spawn_composition` require directly admitted Assets, Animations, Materials, Text Styles, or Compositions. Asset-bound textures are readied transitively without becoming directly authorized spawn inputs.
- External VRMA `clip_asset` libraries, `ctx.cursor.set_image` assets, `ctx:play_sfx` decoded Audio Assets, and `noveltea.stages.mount` destinations must each be admitted for the owning occurrence.
- Expanded Composition nodes and included Model glTF nodes count against both the per-controller transient node budget (default 512, configurable via `maxTransientNodes`) and the global 2,048-node budget.
- Each controller may own at most 64 live transient Models and 16 simultaneously active `play_sfx` voices. Rejected spawns or voices fail closed without modifying committed state or interrupting existing voices.
- `play_sfx` accepts `spatial_binding = {node = handle, ...}` with a live Node handle of the same controller, authored or transient. The effect starts with the next drawn frame. A stale or foreign handle returns `nil, "spatial.stale_node"`. Unmounting the controller stops its effects.
- `node:trigger_audio()` fires the one-shot `audioSource` of a mounted Node. A loop, an interval, a Node without a source or a transient Node is an error, and Audio Sources in transient Compositions do not play. Triggers are never saved.
- `node:trigger_blink()` plays one disposable blink on a Character's root or cast-anchor Node, for both `layered-2d` and `model-3d` Profiles. It obeys the Expression's `blinkPolicy`, does nothing during a blink, and rejects a Node without configured blinking.

## Remappable controls and input order

Use Project Input Actions (`ctx.input:is_action_down(action)` and `on_action(ctx, action, pressed)`) instead of raw key polling for remappable controls. Literal action names are validated during native compilation; unknown dynamic names return `nil, "stage.unknown_input_action"`.

Pointer events dispatch after UI and Layout Surface admission, with the innermost controller containing the hit Input Region receiving first refusal. Returning `true` consumes without capturing; calling `ctx:capture_pointer()` in `on_pointer_down` consumes and captures until `ctx:release_pointer()`, UI consumption, focus loss, pause, unmount, or fault.

A camera feed forwards input when the Surface target and the Layout's `contract.feeds` port both set `forwardInput: true`. Its events use the same callbacks with `event.output` (the Surface name), `x` and `y` in Surface pixels, and `event.inside`. A captured pointer outside the image keeps `region` and `node`, has `inside == false` and carries no hit detail. Keys and gamepad arrive only while the feed has focus, by a press or Tab.

An Input Region with no `target` or `signal` starts off. Turn it on with `node:set_admits_input(region, true)`, for example in `on_mount`, before the Controller can receive its pointer events.

### Gamepad sticks and triggers

Poll analog input in `on_update` or `on_fixed_update`; there is no stick event. This adds a stick to the keyboard movement:

```lua
local stick = ctx.input:stick("left", 0.2) or {x = 0, y = 0}
local pull = ctx.input:analog_axis("right_trigger", 0.05) or 0
```

- `stick` takes `left` or `right` and applies one round deadzone, so diagonals keep their direction. `analog_axis` reads one axis or trigger.
- Sticks run from -1 to 1 with positive Y down. Triggers run from 0 to 1.
- Values return to zero on focus loss, blocking UI, Activity entry and, for gameplay-clock controllers, pause. They stay zero until the gamepad sends new input.
- The gamepad used last supplies the values. Input Actions still work for buttons and triggers.

### Pointer lock for mouse look

Use `capture_pointer()` for an inspection drag. For first-person mouse look, ask for the lock explicitly:

```lua
function M.on_pointer_down(ctx, event)
  if not event.locked then
    return ctx:request_pointer_lock() == true
  end
end

function M.on_pointer_move(ctx, event)
  if event.locked then
    yaw = yaw - event.dx * sensitivity
    pitch = pitch - event.dy * sensitivity
  end
end

function M.on_pointer_lock_changed(ctx, state, reason)
  looking = state == "acquired"
end
```

- While locked, the owner gets every mouse move, press and wheel event, also over empty space and UI. Keyboard and gamepad input follow the ordinary rules.
- Locked events have `locked = true` and the button booleans. Moves add `dx, dy`. Wheel events add `delta_x, delta_y`. Every position, Region, Node and hit field is `nil`, and so are `ctx.input:pointer()` and `ctx:pointer_target()`. Use `ctx:pick_at` for a reticle.
- The first Escape only unlocks and never reaches the controller. A later Escape follows `escapeBehavior`. Gamepad East keeps its normal meaning.
- Focus loss, menus, blocking Layouts, DevTools, gameplay pause (for gameplay-clock controllers) and Activity changes also release the lock. It never comes back by itself, so offer a way to ask again.
- Release the lock before the player must click a HUD. Handle `denied`: Android has no lock, and a browser can refuse one.
- On Web, a request made without a recent click or key press stays `pending` until the player's next one. Ask from `on_pointer_down`, or show a "click to look" prompt while `pending`. The browser keeps the unlocking Escape, so the reason is usually `browser` instead of `escape`. Browsers can refuse a new lock for about a second after that, so let the player retry after `denied`.

## HUD Channel

Set `hudLayout` on the controller attachment to a Layout that declares `contract.hud`. This packages the Layout but does not show it. Mount it from gameplay Lua and connect it:

```lua
noveltea.layouts.mount("compass", "compass-hud", {
  hud = { mount = { owner = "continuous", stage_id = "harbor" }, node = "player" },
})
```

`mount` is the same selector `noveltea.stages` takes, and the Stage must already be mounted. `node` is the path of the Node that carries the controller.

```lua
function M.on_update(ctx, dt)
  ctx:set_hud_value("heading", heading)
  ctx:patch_hud({ speed = speed, markers = markers })
end

function M.on_ui_event(ctx, name, payload)
  if name == "recenter" then heading = payload.heading end
end
```

- `patch_hud` replaces whole fields. One bad name or type rejects the entire patch: check `local ok, err = ctx:patch_hud(...)`. A callback that raises an error publishes none of its writes.
- In RML, bind `{{ hud.heading }}` and use `data-if="hud_connected"` inside `data-model="noveltea"`. A Layout script sends with `Game.ui.send_stage_event("recenter", { heading = 0 })` and reads `Game.mount_context():hud_connected()`.
- Events arrive in order before the next update, and wait while the controller clock is paused. They are dropped if the Mount or controller went away.
- A modal Stage Activity opens its primary Controller's `hudLayout` by itself, over the whole game viewport. Do not mount it. Write the first values in `on_mount`; they are in place before `onshow`. Use `showHud: false` on `run-stage-activity` to start without it. To place controls over an inset Stage, read `activity_bounds` in RML or `Game.mount_context():activity_bounds()` in Lua. Its buttons may only send HUD events, so finish or cancel from `on_ui_event`.
- HUD values are not saved. Write them again from `on_mount` after a load. The snapshot is limited to 64 KiB, an event payload to 8 KiB, and 64 events may wait.

Parent-to-child sample merging gives the child controller precedence on overlapping disposable fields.
