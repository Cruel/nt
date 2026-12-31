# World and Room Presentation

How game state and a Room record become one complete Room target: what is shown, what can be used, and
in what order navigation happens. The Room record itself is described in [Room](../engine/ROOM.md).

Code: `engine/src/presentation/room_presentation.cpp` (resolver),
`engine/src/presentation/room_stage_projection.cpp` (resolved Room to Stage Nodes) and
`engine/src/runtime/runtime_executor_room.cpp` (navigation and refresh). Types are in
`engine/include/noveltea/core/room_presentation_contracts.hpp`.

## Principles

- `SessionState` owns world facts: locations, visits, enabled and visible flags. A renderer, Layout, Lua
  VM or preview never does.
- `ResolvedRoomPresentation` is derived. It is never changed in place or saved.
- One resolver serves entry, load, refresh, preview and shared-Stage neighbours. Never add a second way
  to assemble a Room.
- World identity and visual identity differ. A Scene may show the same Character twice without moving
  or copying them.
- A Room is resolved completely before it is entered. Nothing in it appears bit by bit.
- Every entry has a stable typed ID. Order never depends on hash maps, pointers or Lua tables.
- There is no shared entity base class. Characters and Interactables share small types only.

## World state

| Thing | Location | Notes |
| --- | --- | --- |
| Character (`CharacterWorldState`) | Room or Unplaced | one per declared Character |
| Interactable (`InteractableState`) | Room, Inventory or Unplaced | exact instance |
| Current visit (`RoomVisitContext`) | – | Room, source Room, Exit, cause, entry sequence, visit index |

- A Location names a Room, never a position in it. Where something appears comes from Stage slots, claims
  and drops.
- An Inventory is named by its owner plus its ID. Containment cannot form a cycle. Moving an owner leaves
  its contents' own Location unchanged.
- A failed move changes nothing.
- The entry sequence rises with every committed entry. Loading, refreshing and `resolve` reuse the same
  visit.

## Who appears

- **Characters** appear only through cast entries, on the Room's Stages, with a condition. Being located
  in a Room does not make a Character appear, and an Unplaced Character can be cast.
- **Interactables** appear through a slot claim, a runtime placement or a saved drop, and only if
  visible and located in that Room.
- **Scene actors** belong to one Scene call and disappear with it. They never move a Character. Use an
  explicit world command for that.
- **Props and decoration** cannot be interacted with. Make a real Interactable instead.
- Several things may share a slot. Slots are not locks.

## What can be used

Usable subjects come from the same resolution that is drawn, so the two cannot disagree. A subject must
be enabled and visible after `resolve` hooks have run, and allowed by
[Reachability](../engine/ROOM.md). Enabled, visible cast Characters are subjects. The pointer reaches
one only through a Stage Input Region that targets it; none is generated. Shell and Layout input
rules can still block input.

## Resolving a Room

1. Check the Room and visit.
2. Read the compiled Room, after Room Properties and configuration are applied.
3. Evaluate conditions for overlays, cast, Interactables, props and environments.
4. Run each mounted Stage's `resolve` hook, in mount order.
5. Run the Room's `resolve` hook.
6. Reject duplicate identities, then sort.
7. Resolve text, placements, Exits and usable subjects.

Scoped desired state from Scenes, the visit, the Room or the session is added later by the
[presentation projector](../rendering/PRESENTATION_STATE_AND_TRANSITION_SPEC.md#combining-sources). Any
failure returns diagnostics and publishes nothing.

### The `resolve` hook

A `resolve` hook decides how the current state looks. Its limits are enforced by the `RoomComposition`
binding profile, not only by convention:

- It may read variables, Properties, Character and Interactable state and the visit.
- It changes only the draft, through `noveltea.room_presentation` or `noveltea.stage_presentation`:
  visibility, Node position, lights, Camera Selection, Composition Inputs and Model commands.
- It may not yield, change game state, navigate, start Scenes or Dialogue, play audio, save, or use
  time, randomness or files.
- It cannot create an Interactable. Move one through world state first.
- The same inputs must give the same result. It may run many times, so never count calls.

To add a function to it, follow [Add a Lua function](../runtime/LUA_RUNTIME.md) and choose that profile.

### Refreshing

The current Room is resolved again when a settled transaction reports a changed Room input, any
structural change, or a time change. It is not resolved every frame.

- A refresh is not a new visit. It runs no entry or leave hooks and does not change the visit count.
- If a refresh fails, the last good result for the same visit and locale stays, with diagnostics.
- A refresh does not animate. Animation needs an explicit operation.

## Navigation

`RoomTransitionStage` in `engine/include/noveltea/core/flow.hpp` holds the steps:

1. Check the source `can-leave`, then the Exit condition, then the target `can-enter`.
2. If one is false, run the matching rejection program and hook. The visit is unchanged.
3. Run `before-leave`, then `before-enter`. These may not yield.
4. Resolve the target completely.
5. Commit the switch: visit, history and presentation together. Clear the old visit's state.
6. Play the transition. It is a causal barrier.
7. Run `after-leave`, then `after-enter`. These may yield.
8. Allow input in the new Room.

- Put changes that must be visible during the transition in `before-enter` or `resolve`. Use
  `after-enter` for what starts once the Room is shown.
- **Failure before the commit** keeps the source Room, its state and the visit count.
- **Failure after the commit** keeps the target and faults the navigation. Never go back silently.
- **Entrypoint** and **Directed Room Change** skip the Exit check. A false guard on a directed change is
  reported and ignored; on the Entrypoint it is an error.
- A directed change to the current Room does nothing. An Exit that leads back to the same Room is a real
  entry.
- When a Scene or Dialogue started from a Room ends, play continues in the Room that is current then, not in
  the Room where it started.
- The transition comes from the request, then the Exit, then the project default. The Entrypoint cuts
  unless the request says otherwise.
- Leaving with `resetContinuous` also resets continuous Stages that would otherwise stay.
- A continuous Stage that stays keeps its Camera and that Camera's world position unless the new Room's
  mount names one. See [Inherited Camera](SPATIAL_STAGE_CONTRACTS.md#inherited-camera).

Transition kinds are described in
[Presentation state and transitions](../rendering/PRESENTATION_STATE_AND_TRANSITION_SPEC.md#room-navigation-transitions).

## Saving and loading

Saved: the visit, Room history, Character and Interactable state, Properties, and gameplay-owned desired
state. Not saved: the draft, the resolved Room, condition results, resolved text, animation phase.

On load, the state is restored and the Room is resolved again, including `resolve`. Guards and entry or
leave hooks do not run. State of the current visit attaches to the restored visit and ends when the
player next leaves.

## Editor preview

A focused Room preview uses the same resolver, with chosen variables, Properties, visit and locations.
The document is prepared by `tools/project_authoring/native_focused_preview_preparation.cpp` and shown by
`engine/src/host/focused_preview_presenter.cpp`. A failed preview keeps the last good picture. Hooks run
in an isolated Lua environment and leave nothing behind.

## Tests

- `tests/core/runtime_presentation_tests.cpp` (`noveltea_presentation_tests`): resolution, projection
- `tests/core/flow_executor_tests.cpp` (same target): navigation order
- `tests/script/typed_runtime_session_*_tests.cpp` (`noveltea_script_lua_tests`): hooks, refresh, loading
- `tests/host/static_focused_render_tests.cpp` (`noveltea_host_tests`): focused preview

Test both failure sides of the commit, a load in the middle of a visit, and one Character shown by cast
and Scene at the same time.
