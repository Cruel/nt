# Presentation State and Transitions

What should be on screen, who decides, and how a change is animated without losing track of game state.
To add a feature step by step, use the
[presentation feature route](../runtime/PRESENTATION_FEATURE_ROUTE.md).

Code: `engine/src/presentation/`. Types:
`engine/include/noveltea/core/runtime_presentation_contracts.hpp`,
`presentation_contracts.hpp` and `presentation_operation_contracts.hpp` beside it, and owner and actor
keys in `feature_state.hpp` there.

## Terms

- **Desired state:** what should exist now, such as an actor, a mounted Layout or looping music. It is
  saved when a gameplay owner holds it.
- **Snapshot** (`RuntimePresentationSnapshot`): one immutable, complete result, with a revision number.
- **Operation:** work with a start and an end, such as a fade or a one-shot sound. Never saved.
- **Realization:** textures, documents, voices, tweens. Can always be rebuilt from a snapshot.

These are separate questions, so do not let one answer another: who owns it, how it behaves, where it
draws, and whether it blocks a checkpoint.

## Owners

Every desired record has one `PresentationOwner`:

| Owner | Active | Ends |
| --- | --- | --- |
| Scene | while that Scene call runs | when it returns, is replaced or aborts |
| Dialogue | while that Dialogue call runs | when it ends |
| Current Room | during this visit | at the next successful departure |
| Room | whenever that Room is current | when removed, or with the session |
| Session | always | when removed, or with the session |
| Continuous Stage | while the Stage is mounted | when it leaves the Room stack |
| Shell | menus and title screen | by shell rules; never in a save |

- Two calls of the same Scene are two owners. A save stores the call's position and maps it to a new
  owner on load.
- A failed navigation keeps current-Room records.
- Changing an owner replaces the record.
- Ownership never decides draw order.
- Gameplay code cannot write shell records, and shell code cannot write gameplay ones.

## Identity

Records match by typed ID, never by list position, resource or name. The same Layout can be mounted
twice, and the same Character shown several times. `ActorPresentationKey` is a Character, Room cast,
Scene or scoped key.

## Combining sources

`PresentationProjector` in `runtime_presentation.cpp` builds the snapshot from the resolved Room, stored
desired records, text and choices, and audio.

- Records with different IDs exist side by side. The same ID replaces the old record.
- **Only one can win** for background, camera, chosen placements and Material parameters. The order is
  topmost Scene, current Room, Room, session, then the Room's own value. Removing the winner shows the
  next one.
- Draw order is plane, local order, then ID. Local order means nothing across planes.
- A missing reference, bad placement, duplicate ID or wrong owner fails the whole snapshot. The last one
  stays.

The projector first builds a short-lived draft with background, actors, props and environments, then
`RoomStageProjection` turns it into Stage Nodes. The snapshot itself holds mounted Stages, Layouts, text,
hotspots, postprocess effects, Material parameters and audio. Actors and props are not separate families
in it. Backends read only the snapshot and operations, never `SessionState`, Flow or JSON.

The snapshot is published once per settled transaction, with the matching UI view. Backend progress does
not change its revision. Applying the same snapshot twice does nothing.

### Planes

`WorldBackground`, `WorldContent`, `WorldOverlay`, `GameUi`, `MenuOverlay`, `Modal`, `Transition`, `Debug`,
drawn in that order. A mounted Layout's plane decides where it draws, not its kind or slot. The Map image
is a `GameUi` underlay.

### Layout mounts

Each mount has its own ID, owner, plane, order, clock, input mode, pause policy, visibility and dismissal
rule. Changing the policy publishes a new record; the UI adapter keeps no hidden override. Showing a
Layout does not imply it takes input or pauses the game.

### Postprocess

At most four effects per scope. `world` applies before Game UI, `full-game-viewport` after it.

## Operations

`PresentationCoordinator` owns every operation: ID, target, replacement, blocking and ending. A backend
reports what happened; only the coordinator changes the lifecycle. States are accepted, running, then
completed, cancelled, replaced or failed.

Every finite operation has a positive duration, clock, easing, skip rule, and exact source and target
revisions. `AuthoredPresentationOperation` lists the requests; `lower_finite_operation()` in
`presentation_operation_requests.cpp` turns each into a target and an effect. Neither holds callbacks or
backend handles.

### Starting one

1. Stage the target state and keep the source for undo.
2. Accept the operation, tied to those revisions. The transaction waits.
3. Prepare assets, Stage, Layouts and the effect.
4. Commit leases and publish the target. Older work on the same target is replaced now, not earlier.
5. Settle the checkpoint, then continue the program.

If step 3 fails, the source state returns and the old picture keeps running. This also applies to
operations nobody waits for, so that steps in a Scene do not merge.

### Rules

- Desired state always holds the final value, even while the animation runs.
- If source and target are the same, finish at once without an operation.
- A new operation replaces only one on the same target. Two actors can animate together.
- Eases of Composition Inputs and of a Stage Node transform take over single channels instead. See
  [Channel ownership](#channel-ownership).
- **Skip** jumps to the target and reports completed. A non-skippable operation stops fast-forward.
- **Cancel** is for ended owners, resets, loads and aborts. It never pretends to be completion.
- Gameplay operations use the gameplay clock and freeze when the game pauses.
- Progress comes from clock time, never from a frame count.

### Channel ownership

`position`, `rotation` and `scale` of a mounted Stage Node, and the `lens` of a Camera, each belong to their
latest writer. No track writes the lens. `SessionState` holds the serial of each write. It rolls back with a failed admission and is
never saved.

- A direct change takes over the channels that it sets or clears. It can be instant or a
  `DirectTransformOperation`, which eases from the finite layer on screen to the committed value.
- A finite `stage-motion` takes the channels of its track, also on descendant Nodes, from direct eases.
  Two `stage-motion` operations on the same target still replace each other whole.
- A channel that was taken over leaves the running operation. A committed track also stops hiding the new
  value behind its source pose. Its other channels, clock, markers, wait and barrier continue.
- When an operation loses its last channel, `StageTransitionBackend` reports it as replaced. The
  coordinator ends it once and releases its wait and barrier. Its later markers are dropped. A track that
  animates none of these channels always plays to its end.
- `validate_stage_transform_ease()` refuses a scale that reaches or crosses zero, and a turn that leaves a
  clip unaligned between two aligned ends. The refused operation changes nothing.

### Checkpoints

| Class | Meaning | Used for |
| --- | --- | --- |
| Reconstructible | can be rebuilt; never blocks | loops, mounts, actors, looping audio |
| `CausalBarrier` | blocks a new checkpoint until it ends | awaited work, Room navigation, voices and gameplay sounds, motion that sends signals |
| `Disposable` | may be dropped; must have no gameplay effect | effects nobody waits for, UI sounds, seeks |

The class follows from the request, in `normalize()` in `presentation_coordinator.cpp`. Whether something
can be skipped does not change it. Saving during a barrier writes the previous checkpoint.

### Cameras

Pan, zoom and rotation change the saved view. Focus, shake, punch and flash do not. Focus captures its
target once and does not follow it. `contain` keeps the view inside the world bounds; `overscan` does
not.

Which Camera a Stage output shows is separate from that view and from Node transforms. A
[Camera Selection](../architecture/SPATIAL_STAGE_CONTRACTS.md#output-names-and-camera-selection) is keyed by
selection owner, physical mount and output, and its owner can differ from the owner of the mount. Changing
the winning selection publishes one cut or one `CameraSelectionOperation`. A write that leaves the winner as
it was publishes nothing and starts no operation.

A `CameraSelectionOperation` animates one output's view. The target revision already holds the selection.

- Its target is the physical mount and the output's authored index, so outputs blend and replace
  independently. The index is live only and never saved.
- `StageTransitionBackend` captures the neutral view of the source once, then evaluates the target Camera
  each frame. Neutral means with ambient and finite motion, and without Controllers, Reactive Drivers and
  emphasis. Reactive Drivers, shake, punch, focus and flash apply over the blended view.
- The sample re-evaluates the retained output with a view override. The Stage is drawn once per output.
- It completes at admission when the source or target has no realized output, the projection kinds differ,
  both views are equal, or a Room Camera navigation owns the output.
- A Room Camera navigation starts from the blended view and ends the blend as replaced. So does any later
  revision that shows another Camera on the output.

### Material parameters

A desired parameter is keyed by owner, occurrence, Material and uniform. It holds a value or a binding to
a Property. A transition animates between two values and never changes a binding.

## Scene transition groups

`TransitionGroup` animates a set of changes as one:

- Children may set or clear the background, change an actor, or change a Layout on a world plane. Nothing
  else: no game state, waits, Lua, audio or navigation.
- All children are checked first. If one is invalid, none happen.
- It never absorbs steps before or after it.
- It covers `WorldBackground`, `WorldContent` and `WorldOverlay`, not Game UI or ActiveText.
- Kinds: `cut` (no duration, no wait), `fade` (through a color, black by default) and `dissolve` (no
  color).

## Room navigation transitions

Navigation is its own operation, because it commits a Room change. The order of steps, failures and the
choice of transition are in
[World and Room presentation](../architecture/WORLD_AND_ROOM_PRESENTATION_SPEC.md#navigation).

- Kinds: `cut`, `fade`, `dissolve`, `material`, `camera-blend` and `camera-track`. Easing is `linear`,
  `ease-in`, `ease-out` or `ease-in-out`.
- `material` uses a Transition Material, which receives both finished scenes and the eased progress.
- `camera-blend` and `camera-track` need exactly one continuous Stage that stays mounted, or a named
  `stage`. The target is drawn once.
- `camera-track` needs a finite, replacing Motion Track on the camera itself, with no markers.
- Both camera kinds end on the target camera. If the retained camera is unusable at run time, the
  change becomes a cut with a diagnostic.

## Audio

Looping music and ambience are desired state with their own IDs, so several can play together. One-shots
are operations and may overlap. Loading or a device reset starts fresh loops and never replays a finished
one-shot. A sound that cannot start fails; it never takes over another. See
[Audio playback](../runtime/AUDIO_PLAYBACK.md).

## Saving and recovery

Saved: gameplay-owned desired records, plus enough ownership to rebuild them. Never saved: the snapshot,
operation progress, loop phase or any backend object. The exceptions for model motion are in
[Motion Track](../engine/MOTION_TRACK.md).

- **Load:** end all operations, restore state, give owners new identities, resolve, publish one new
  snapshot. No completion is invented for work that was running.
- **Device or document reset:** rebuild from the current snapshot. A barrier that cannot be rebuilt fails;
  it does not count as completed.
- **Thumbnails** are kept only if both the saved checkpoint and the displayed revision still match. A
  save without one is valid.

## Tests

`tests/core/presentation_coordinator_tests.cpp`, `runtime_presentation_tests.cpp` and
`presentation_checkpoint_contracts_tests.cpp` there, all in `noveltea_presentation_tests`. Test both a
rejected start and a load while the operation runs.
