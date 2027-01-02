# Layout Mounts

A Layout record is a reusable resource. A **Mount** is one use of it in the running game. This document
covers identity, inputs, signals, saved state and contextual placement. For the record, see
[Layout](../engine/LAYOUT.md). For contexts and input order, see [RmlUi Runtime UI](RMLUI_RUNTIME_UI.md).

## Identity

A Mount is identified by its owner (session, Room visit or Flow) and a key such as a Scene slot, a Room
overlay or a Lua instance ID. Each time it is created, it also gets an occurrence token.

- Changing inputs, order or visibility keeps the occurrence. Changing the Layout keeps the key, but makes a
  new occurrence with new UI.
- Events, signals and state commits carry the token, so late ones from an old occurrence are rejected.
- When the owner ends, its Mounts end.

Room overlays and Layouts attached to a Room placement both draw in `WorldOverlay` and share one order. An
overlay has `order`, and an attached Layout has `layoutOrder`. An attached Layout takes the exact place and size
of its placement and follows the Room Camera. An overlay covers the whole view.

Lua mounts a Layout with `noveltea.layouts.mount(instance, layout, options)`. The whole call is checked
against the contract. If it fails, the earlier Mount stays as it was.

## Contract

`contract` in the record declares what a Mount may exchange with its owner:

- **Inputs** are read-only values: a literal, a Variable, a Property, or a facet (runtime mode, current
  Room, or whether gameplay is paused). Bound values are read again after gameplay settles.
- **Signals** are named messages to the owner. A Mount must connect a signal before the Layout can send it.
- **State Shape** describes the state a Layout may save. The schema is `layoutContractDataSchema` in
  `authoring-layouts.ts`.
- **HUD** (`contract.hud`) declares disposable typed `fields` (each with a recursive shape and required
  `defaultValue`) and `events` (typed payload fields) independent of a Stage. `any` is accepted only inside
  `contract.hud`, subject to finite, non-empty-key Persistable Value checks and depth limit 16. Each HUD
  contract allows at most 64 fields, 64 events, and 64 KiB of default snapshot data (8 KiB per event
  payload, 64 pending events per Controller). Logical byte accounting is identical on native and Web:
  `null`=1, `bool`=1, `integer`=8, `number`=8, `string`=4+UTF-8 bytes, `array`=4+sum(items),
  `object`=4+sum(4+UTF-8 bytes(key)+value). HUD declarations create no saved slots and leave `sc2:` hashes
  unchanged.

Contract names may use underscores, unlike Project IDs, so Lua can write `saved_count`.

In an event, `Game.mount_context()` gives `input`, `signal`, `state` and the other functions. They are listed
in the [Lua binding reference](../runtime/LUA_BINDING_REFERENCE.md).

## HUD Channel connections

A Stage Controller that sets `hudLayout` may supply the HUD Channel of that Layout. The reference brings the
Layout into validation, packaging and readiness, but mounts nothing. Mount the Layout and name the Controller:

```lua
noveltea.layouts.mount("compass", "compass-hud", {
  hud = { mount = { owner = "continuous", stage_id = "harbor" }, node = "player" },
})
```

`mount` is the Stage selector from `noveltea.stages`: `stage_id` for a `continuous` Stage, `slot_id` for other owners. `node` is the
path of a Node in that Stage whose Controller names this same Layout. The Stage must already be mounted.
Controllers inside a mounted Composition cannot be reached. One Controller may supply several Mounts.

- The Controller writes with `ctx:set_hud_value` and `ctx:patch_hud`. RmlUi sees at most one combined
  snapshot per frame, and RCSS or RML reads it from the Mount-local `hud` root. Values hold while the
  Controller clock is paused.
- The Layout sends with `Game.ui.send_stage_event(name, payload)`. The event waits in the Controller's queue
  and reaches `on_ui_event` on its next running update, never inside the RmlUi callback. At delivery, both
  occurrences, the Mount's input authority and the Stage's input admission are checked again. An event that
  fails is dropped and never goes to a replacement.
- When the Controller is missing, faulted or replaced, `hud` returns to the contract defaults and
  `hud_connected` is false until a matching Controller runs.
- A save keeps only the connection, as the physical Stage Mount and Node path. Values, writes and queued events are never saved
  or replayed.

## Camera feed connections

A custom screen `GameUi` or `Modal` Layout that declares `contract.feeds` binds each port to a public
Stage `SurfaceOutput`, either in a Scene `set-layout` step's `feeds` list or in Lua:

```lua
noveltea.layouts.mount("evidence-viewer", "evidence-layout", {
  feeds = {
    closeup = { mount = { owner = "continuous", stage_id = "evidence-stage" }, surface = "closeup" },
  },
})
```

- `mount` uses the same public Stage selectors (`invocation`, `active-room`, `runtime-session`, or
  `continuous`). Room aliases normalize to their canonical continuous Stage identity; private
  Composition Nodes and implicit Stage creation are rejected.
- `surface` must match an exact public `SurfaceOutput` name on the mounted Stage. Multiple elements
  or Mounts bound to the same `{StageOccurrenceId, RenderSurfaceId}` share one completed
  `RenderSurfaceLease` with zero pixel copy.
- Saves persist only the durable declaration (`port`, owner, slot, `surface`). Tokens, leases and
  occurrences are hydrated fresh after restore, cut, remount, resize or context change.
- Producer loss disconnects the feed and displays the unavailable placeholder until a fresh
  occurrence publishes the surface. Failed candidate admission preserves the previous document,
  captures and leases.
- Camera feeds leave `sc2:` save-contract hashes unchanged.

### Forwarded input

A feed is display-only until both ends opt in with `forwardInput: true`: the Stage's Surface Output target
and the Layout's `contract.feeds` port. Both default to false. Then the pointer on the visible image, and
the keys and gamepad while the feed has focus, go to the producing Stage's Controllers and to nothing else.

- **Admission:** the producing Stage Mount must admit input and may not be a Room Stage during a modal
  Activity. A Layout that blocks gameplay does not block its own feeds
  (`RuntimeLayoutManager::admits_display_input()`), but any other blocking or modal Layout does. So do
  Hide UI, a Shell menu, DevTools and a pointer lock. During a gameplay pause the feed keeps the event but
  Controllers on the gameplay clock do not get it.
- **Pointer:** the topmost element under the pointer wins, so a button over a feed keeps its press. A point
  on a letterbox bar, outside a clip or rounded corner, under a mask, or below a perspective transform does
  not reach the Stage. Inside the image a miss is still consumed.
- **Recipient:** input reaches Controllers only. It never starts Exploration, Hotspots, another feed, a drag
  or a pointer lock, and never crosses a second feed.
- **Capture:** `ctx:capture_pointer()` pins the pointer, button, display, producer, Node and Region. Losing
  any of them cancels the capture without `on_pointer_up`, and the real release is swallowed. Moves outside
  the image keep coming with `inside = false` and unclamped pixels.
- **Focus:** a press or Tab focuses a feed, hover never does. Tab moves on. Escape or gamepad East first
  cancels a captured gesture, then leaves the feed. Held Controller input is cleared on every transfer.

DevTools reports the port and the reason a feed took or refused an event (`CameraFeedInputReason`).
[Camera feeds](../architecture/SPATIAL_STAGE_CONTRACTS.md#camera-feeds) has the Stage side.

## Activity overlays

`run-stage-activity` mounts the primary Controller's `hudLayout` and connects it. No `noveltea.layouts.mount`
call is needed, and secondary Controllers never open one.

- The overlay lies in front of `GameUi`, above gameplay Layouts and Session Stages and below Shell and DevTools.
  It covers the whole game viewport, even when `bounds` insets the Activity Stage.
- `activity_bounds` in the model and `Game.mount_context():activity_bounds()` give the Stage's place as fractions
  from the top-left. Any other Mount has `available = false` in the model and gets `nil` in Lua.
- `on_mount` runs before anything is shown. If it finishes, cancels or faults there, neither the Stage nor the
  overlay appears. Otherwise its HUD writes are in place before `onshow`.
- Empty overlay space passes input to the Activity Stage. Clicks outside both go nowhere. Escape follows the
  Controller's `escapeBehavior`, and VN Hide UI does not hide the overlay.
- It ends with the Activity: on completion, cancel, fault, Load, Rollback or reset.

Every other gameplay Layout is ambient while an Activity runs. It loses focus, input, pause, dismissal and
cursor requests, but keeps its document, state and HUD values, and gets no `onhide` or `onshow`.
`duringModalActivity` only decides whether it can be seen: `hide` is the default, and `visible` keeps it on screen
for display. Set it on a `set-layout` event, on a Stage Node's `canvasLayout`, or as `during_modal_activity` in
`noveltea.layouts.mount`. It is saved with the Mount. `set-layout` inside a transition group always uses `hide`.
Layouts drawn on a Surface inside a Stage follow that Stage instead.

During an Activity, gameplay Layouts and the overlay may read gameplay, move the cursor and send HUD events.
Gameplay input, state commits, VN controls and Shell commands from them are refused with
`runtime_ui.activity_read_only`. Only the primary Controller can finish or cancel.

## Saved state

A Layout saves only what it commits: `context:commit_state(scope, value)`. Never treat Lua variables, focus,
scroll position or animation as saved.

- Scopes are `visit`, `room`, `flow` and `session`, where the owner allows them. State ends with its scope, not
  with the Mount.
- State belongs to the Mount's key within that scope, not to the Layout. Give a Lua mount a fixed instance ID
  if it should find its state again. A child opened without an ID gets a new key each time.
- `context:state(scope)` returns the default when nothing was committed, and saves nothing. `clear_state`
  brings the default back.
- Only values that match the State Shape are accepted. Functions, userdata, cycles, metatables and arrays
  with gaps are rejected. `context.null` stands for a saved null.
- Mounts are saved with their Layout, policy, inputs and signals, but without their Trigger Context or parent.
  After a load they are created again with new occurrences. If a Layout
  cannot rebuild itself, the load fails. If that happens later in normal play, the state stays and the
  problem is reported.
- A new Mount is prepared while hidden and without input. `show` runs after the Layout has its size, so
  `onshow` can measure elements. Style changes made there appear in the first visible frame.

## Contextual Mounts

A Mount opened by a click may carry a **Trigger Context**: the pointer position and source bounds at that
moment. It holds no handles, so it stays valid after the source moves or disappears.

| Function | Gives |
| --- | --- |
| `context:trigger()` | The saved geometry in this Layout's coordinates |
| `context:position_hint()` | A suggested position: pointer, else source center, else view center |
| `context:anchor(...)` | A position beside the source for a given size, flipped when it does not fit |
| `Layout.clamp_to_viewport(...)` | A position moved just enough to stay in view |

They return numbers and never move anything. The Layout decides what to do with them. Without a Trigger
Context, the `context` functions return `nil`.

- `context:dismiss()` closes this occurrence only.
- `context:present_child(layoutId, instanceId?)` opens a child with the same Trigger Context. Children close
  with their parent.
- A replacement group allows one member at a time. Normal Inventory screens use one. A contextual child
  Inventory from `present_child_inventory()` can stay open beside them.

## Lua helpers

`Layout.*` is defined in `engine/assets/system/scripts/bootstrap.lua`. It runs once in the UI's own Lua VM.
Gameplay sessions have separate VMs, so globals from a Project's Bootstrap Module are not visible to Layouts.
Put pure Lua UI helpers in that file, not in C++ strings.
