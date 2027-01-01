# Separate Camera Selection from Stage Node motion

Status: accepted. Implemented in #1077 to #1088. Certification evidence and open gates are in #1089.
This records the design for
[same-Stage camera choreography](../runtime/plans/INTERACTIVE_GAMEPLAY_ROADMAP.md#1-same-stage-camera-choreography--direct-stage-transformfov-easing)
([#1076](https://github.com/Cruel/nt/issues/1076)).

## An output selects a Camera, and the mount owns the Camera's pose

A Dialogue can cut to the witness and yield the picture back to its caller. Moving the
witness Camera has a different consequence. Every output using that Camera sees the move,
including a monitor that never changed its selection. Giving each invocation a private
transform would make the same Node have competing poses for picking, motion and saving.

Keep the target mount separate from the owner of a Camera Selection. A viewport may have
an ID. A Render Surface output already has one in its surface name. Both share a single
namespace within the Stage. Omitting the selector means the first authored viewport.
Selection never depends on which viewport happens to be visible or on a saved array index.

For each mounted output, the innermost participating Scene or Dialogue invocation wins,
followed by the Current Room visit, continuous Stage, Runtime Session, resolved mount and
authored output. Dialogue Handoff suspends the Dialogue's participation until it resumes.
An explicit clear may blend to the current winner. Owner exit reveals that winner immediately.
A hidden write updates its own layer without starting a blend or a wait.

An explicit selection equal to the visible Camera still pins that owner's choice. Otherwise
a later change underneath could move a shot that the author meant to hold. The same rule
applies to transforms and lenses. Omit absent overrides, preserve explicit equal values,
and avoid starting an operation for identical endpoints. Repeating an identical selection
on its owner or clearing an absent selection succeeds without disturbing the picture.

Scene Events and Dialogue cues use `owner` and `target.slotId` to find the physical
mount, including through inherited Scenes and Room-local aliases. Only Camera Selection
has a separate `selectionOwner`. It defaults to the issuing invocation. A visit can
override a Room or continuous mount, a continuous owner can override its own Stage and a
Session owner can override a Session mount. Unmounting the target removes every layer
on it. A later mount in that slot must never acquire the previous shot.

Keep Room mount inheritance separate from these overrides. A temporary close-up must never
become the next Room's baseline. A continuous override survives a change in Room defaults
until cleared, reset or unmounted. Use a visit override to yield on departure. For a choice
that should recur on later visits, use a Property and Room resolution. There is no persistent
Room selection layer. Restore must reconstruct the underlying selection independently of
which Camera Nodes have saved transforms.

## Inheritance preserves a position across Room changes

When a continuous Stage is retained with `camera: inherit`, a Room resolve hook may place
the Camera's parent elsewhere. Preserve the primary mount Camera's world position across
that handoff. Let the destination determine orientation and lens through ordinary
resolution and desired state. On fresh entry without a retained baseline, use the authored
primary Camera.

Save the inherited Camera address and any necessary local position compensation sparsely
on the continuous mount, separate from explicit Node overrides. Restore them directly.
Guessing from saved transforms is ambiguous as soon as an author positions two Cameras.
Recomputing the correction from a previous frame also fails on Load, where no such frame
exists. Reset and unmount discard this state.

Compute the correction once on successful retained handoff. Compare the outgoing baseline
Camera's committed world origin, including its old correction, with the incoming origin
before correction. Convert the difference through the new parent's inverse linear transform.
Replace the old correction and reject a singular parent atomically. Ordinary recomposition
keeps the correction. A named Room Camera handoff discards it.

Apply this local displacement once after desired position and before replace motion. This
lets absolute motion land where authored. Both gameplay getters and Controller local reads
include the correction at that layer. A successful position set, clear, transform reset
or committed position replacement consumes it. Capture the compensated source before an
ease. Committed additive position starts from the compensated base, and Controller
`commit_transform()` stores the effective local pose, each consuming the correction once.
Rotation, scale, aim without position, lens, temporary selection, ambient motion and
transient operations leave it intact. Failed admission changes nothing.

Save File V1 keeps transforms in `stageNodes` and adds an optional lens override there.
Store Camera Selections separately by override owner, physical mount and output. An omitted
selector and an explicit ID for the same primary viewport must address the same entry.
Remap invocation identities on restore. Omit unused extensions and keep the same `sc2:`
Save Contract hash for unaffected Projects.

## A blend changes one view

Capture the interrupted output's neutral view once. Blend to the destination Camera's live
neutral world pose and lens, so a moving rig arrives without a jump. Both endpoints exclude
disposable Controller and Reactive Driver changes. Reactive Drivers apply after the blend.
Compatible temporary emphasis applies over the view and stays out of captured endpoints.
Room navigation takes precedence over a conflicting blend on the same output.
Different projection kinds cut with a diagnostic. A Canvas rotation that would turn an
unisolated child clip fails admission, even if both endpoints are axis aligned.

A valid hidden output still takes its new selection. Blend visible viewports and actively
consumed surfaces with a realized source. Otherwise settle immediately without waiting or
allocating passes to animate an invisible image. Unmount cancels outstanding work. Route
the internal World Camera pose request through the same transform admission and sampling
path so it cannot bypass channel replacement or apply compensation twice.

Live picking uses the sampled neutral frame under the usual input rules. Picking at the
destination immediately would expose targets the player cannot yet see. Replay uses the
resolved interaction and headless visibility uses committed state. The implicit Audio
Listener follows the blended view of the first visible viewport. Explicit listeners retain
their Node. Authoritative `activeCamera` gaze uses the committed Camera, keeping a single
Model pose across outputs.

## A direct change commits once

Scene Events, Dialogue point cues and gameplay Lua share the same changes. Pure resolution
only edits the draft. Public Stage Nodes at any depth are eligible. Composition internals
stay private. Position, rotation, scale and the Camera's native lens value belong to the mount.
Canvas uses zoom, perspective uses vertical field of view and orthographic uses vertical size.
Controller magnification stays disposable.

The three operations are `set-stage-camera`, `set-stage-transform` and `set-camera-lens`.
Zero duration means an instant change. A positive duration uses the same timing and wait
rules as eased Composition Inputs. Scenes start Events in authored order. Overlapping
timeline clips do not guarantee simultaneous admission. A transform change may include a Camera
lens change in the same patch, including in Lua. Validate and publish both together with
one clock and completion handle. Later writes can still take over each channel independently.

Node addresses have an empty `compositionInstances` list. Canvas rotation uses
`rotationDeg: [0, 0, z]`. Reject nonzero X or Y, and reject scale easing through zero.
Apply `resetAll`, then `clear`, then `set`. Reset owns position, rotation and scale only.
Pivot and billboard stay untouched. Clear the lens explicitly with `clear: [lens]` or
through the standalone lens command. Reject empty requests, conflicting set and clear
channels, and lens writes on a Node without a Camera. Aim and explicit rotation compete
for the same channel.

World `lookAt` captures one rotation. Use the destination transform after reset, clear and set,
and aim local −Z toward a world point or a public Node's transformed pivot. Only a Node target
accepts a target-local offset. World up defaults to +Y. Reject ambiguous or degenerate aims
before committing. Save the resulting local rotation so later movement of the target cannot
change a restored shot.

Follow [ADR 0027](0027-animated-composition-inputs-and-ambient-motion-entries.md). Commit the
destination at admission. Sample a direct ease's source at the finite operation layer so
additive motion applies exactly once. An eased clear follows the live value underneath.
An ambient replace track can cover the saved result again when the ease ends. Warn with
`motion.ease_returns_to_ambient` and leave the Ambient Motion Entry under author control.

## Gameplay Lua reads committed state

Use structured mount selectors and slash-separated Node paths for the new gameplay calls.
Exactly one ID field is legal. `continuous` requires `stage_id` and forbids `slot_id`.
`invocation`, `active-room` and `runtime-session` require `slot_id` and forbid `stage_id`.
Room aliases and direct continuous references resolve to the same accessible live mount.
The existing Light and Composition Input calls retain their signatures. Camera, transform
and lens queries return committed values without animation progress or disposable offsets.
Only yield-capable gameplay scripts can await changes. Gameplay Layout events and tooling
can queue non-waiting changes. Stage Controllers retain their existing authority.

`set_transform` and its waiting variant accept a synchronized `lens` field. Lua uses
`reset = true` like Composition Inputs, and a dense, duplicate-free `clear` list. Reject
`reset_all`. With `clear = true`, `set_camera` requires a nil Camera path, while
`set_camera_lens` requires the target Camera path and a nil lens patch. Reject a non-nil
value in the argument being cleared. Nil alone never clears.

`get_camera(mount, output?)` returns the selected path and defaults to the first authored
viewport. `get_camera_lens` returns just the native lens field. `get_transform` returns
parent-local position, canonical `rotation_deg` and scale. Return fresh tables from the
latest committed publication. Pending commands are invisible until published.

Use one deterministic YXZ decomposition for all gameplay targets. For the rotation matrix
R of the normalized quaternion, use one-based row and column indices and
`c² = R21² + R22²`. When `c² > 1e-10`, return X = atan2(−R23, √c²), Y = atan2(R13, R33)
and Z = atan2(R21, R22). At or below the threshold, fix X to 90° with the sign of −R23,
set Z to zero and put the coupled turn in Y = atan2(−R31, R11). Thus at +90° the
returned Y is yaw minus roll, and at −90° it is yaw plus roll. Return degrees with
X in [−90, 90], Y and Z in [−180, 180), and positive zero. Equivalent quaternion signs
must give the same result. Require reproducible branch selection and script-visible
rounding across native and Web, including the threshold and half-turn wrap. This keeps
read-modify-write scripts independent of arbitrary choices at gimbal lock.

The pure `stage_presentation` setters `set_node_transform`, `set_camera_lens` and `set_camera`
work on the current Stage draft without a slot in a Stage hook. A Room hook supplies the slot.
Stage resolution precedes Room resolution and saved overrides win over both. An aim in a
hook reads the draft at that call. Draft changes have no timing, wait or persistent owner.

## Replacement respects both channels and operations

Two finite `stage-motion` operations retain whole-operation replacement on the same exact
target. Between direct changes, or between a direct change and a finite track in either
order, the later write takes over only the channels it names, including on descendant Nodes.
Apply that rule to both the finite sample and any temporary restoration of pre-commit values.
Otherwise an older committed track can undo a newer write. Each vector and rotation is
one channel. Write serials and interpolation progress stay out of saves.

While any channel remains, the original operation retains its timeline, markers, wait and
checkpoint policy. When the last channel is taken over, end it once as replaced. As in
[ADR 0005](0005-declarative-motion-and-composition-contracts.md), replacement cancels uncrossed
markers, while Skip delivers them. A marker-only track has no channel a direct write can
take over. It remains live unless another `stage-motion` replaces it or its ordinary
lifecycle ends.

On a [Line Interrupt](0028-voice-playback-prepared-speech-tracks-and-dialogue-reveal-authority.md),
keep crossed changes and discard uncrossed cues. Settle skippable awaited work on acceptance.
Non-skippable awaited work blocks interruption. Non-awaited work can continue with its owner.
Ending a Dialogue removes its Camera Selection and leaves changes on surviving mounts intact.
