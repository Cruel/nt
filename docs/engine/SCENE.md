# Scene Component

## Contract

Scene is the visual-novel orchestration component. Never call it a Cutscene in new code. A
`SceneDefinition` owns immutable metadata, one invocation Stage policy, and a specialized flat
`SceneProgram`. Scene is not a universal command stream, graph VM, keyframe VM, or polymorphic
controller.

Scene is an immutable orchestration definition, not a stateful Property or Trait owner. Mutable Scene execution state belongs to each Scene frame/invocation in the Runtime Session.

Optional typed Story `narrativeRefs` may be attached to the Scene record or
an individual stable-ID Scene Event operation for authoring traceability; these
are not gameplay predicates and never compile. A Scene Event operation is not
a narrative Story Event. See [Project narrative traceability](PROJECT.md#optional-narrative-traceability-529).

## Program

A Scene is an ordered sequence of stable semantic Events. `sceneStepTypeValues` in
`authoring-scenes.ts` lists the operations:

- Presentation: `set-background`, `actor-cue`, `set-layout`, `material-parameter`,
  `postprocess-effect`, `transition-group`
- Stages: `mount-stage`, `unmount-stage`, `run-stage-activity`, `stage-motion`, `stage-playback`,
  `set-composition-inputs`, `set-stage-transform`, `set-camera-lens`, `set-stage-camera`, `set-stage-light`,
  `set-stage-parameters`, `set-stage-audio-playing`, `set-stage-audio-loop-range`, `trigger-stage-audio`, `inject-stage-impulse`,
  `model-playback`
  An ambient `stage-motion` step names an [Ambient Motion Entry](MOTION_TRACK.md#live-realization-scene-cues-and-persistence)
  with `entry`.
- Text, audio and video: `show-text`, `audio-cue`, `audio-filter`, `play-video`, `video-playback`
- Gameplay: `set-variable`, `gameplay-effect-batch`, `runtime-world-transaction`,
  `directed-room-change`, `navigation-attempt`, `call-interaction`, `run-lua`
- Flow: `call-scene`, `start-detached-scene`, `call-dialogue`, `resume-dialogue`, `wait`,
  `conditional-branch`, `choice`
- `comment`, which is editor-only and removed by compilation

Every runtime Event has a stable ID, an editor-visible timeline track, explicit start and duration
values, and zero or more completion dependencies on earlier enabled runtime Events. Each operation
contains only fields valid for its variant, including condition, wait, and safe-point data where
meaningful. Any runtime Event may set `blockRollback` to clear earlier rollback history. `show-text`
and Choice options also have seen-text tracking (`seenTracking`, `seenKey`); see
[Player profiles](../runtime/PLAYER_PROFILES.md).

In physical Scene YAML, Event, Input and Outcome labels default to their own IDs. Event timelines
default to `{ trackId: main, startMs: 0, durationMs: 0 }`; authors may omit the whole timeline or
any default member. Stable IDs and operation discriminators stay explicit, as do non-default
gameplay policies. The normalized model retains the expanded labels and timeline values.

### Easing Composition Inputs

`set-composition-inputs` changes inputs at once by default. With `durationMs` above 0, the picture eases
from the displayed value to the new one:

```yaml
- id: storm
  type: set-composition-inputs
  owner: active-room
  target: { slotId: main, address: { compositionInstances: [], terminal: [weather] } }
  set: { rain-intensity: 0.8, sky: { $ref: { collection: assets, id: night-sky } } }
  durationMs: 3000
  easing: ease-out
  await: true
```

- **Fields:** `durationMs` (0), `easing` (`linear`), `clock` (`gameplay` or `unscaled`), `skippable`
  (`true`) and `await` (`false`).
- **State:** the final values are saved when the step starts. Load and Rollback show them.
- **What eases:** `number`, `vec2`, `vec3` and `color` inputs. Other inputs, and inputs that reach an
  entry's `playbackRate`, switch at the start. A step in which nothing eases does not wait.
- **`clear` and `resetAll`** ease toward the value underneath and follow it if it changes.
- **Takeover:** a later change, eased or instant, takes over only the inputs it names. `resetAll` names
  all of them. An awaited easing ends early when every input is taken over.
- **Saving:** an awaited easing blocks checkpoints until it ends. Any other easing does not.

Each change gives its inputs a new serial in `SessionState`. The serials are not saved. The easing in
`StageTransitionBackend` moves an input only while its own serial is the latest.

Lua uses the same rules through `noveltea.stages.set_inputs` and `set_inputs_and_wait`. The queueing is
described in [Lua binding behavior](../runtime/LUA_BINDING_REFERENCE.md#composition-input-changes).

### Moving a Stage Node

`set-stage-transform` changes the local transform of one public Node, at any depth:

```yaml
- id: step-closer
  type: set-stage-transform
  owner: active-room
  target: { slotId: main, address: { compositionInstances: [], terminal: [rig, witness] } }
  set: { position: [0, 0, 2], rotationDeg: [0, 30, 0] }
  clear: [scale]
  durationMs: 800
  easing: ease-in-out
  await: true
```

- **Order:** `resetAll`, then `clear` (`position`, `rotation`, `scale`, `lens`), then `set` (`position`,
  `rotationDeg` or `lookAt`, `scale`, `lens`). `resetAll` clears the first three only, never the lens, pivot or
  billboard. A step needs at least one change, and it cannot both `clear` and `set` a channel.
- **Lens:** a Camera Node also accepts `set: { lens: { fovDeg: 35 } }`, with the values of
  [Camera lenses](#setting-a-camera-lens). The move and the lens start and end together.
- **Values:** complete vectors relative to the parent Node. A Canvas Node rotates with `[0, 0, z]`.
- **Target:** `owner` and `slotId` find the mounted Stage, which keeps the value. In an inherited Scene,
  `invocation` therefore changes the caller's or Room's mount, and the value outlives the Scene. An
  isolated Scene cannot reach a continuous Stage of the Room. Nodes inside a Composition are private.
- **Timing, saving and takeover** follow the rules above, per channel. Finite `stage-motion` takes part
  in them too; see
  [Channel ownership](../rendering/PRESENTATION_STATE_AND_TRANSITION_SPEC.md#channel-ownership).
- **Equal values:** setting the value that already shows still saves it, so a later change underneath
  cannot move the Node. It does not ease or wait, unless the picture is still moving.
- **Inherited Camera:** naming `position` in any way drops the
  [offset](../architecture/SPATIAL_STAGE_CONTRACTS.md#inherited-camera) that an inherited
  Camera kept from the last Room.
- **Refused when easing:** a scale that reaches or crosses zero, and a turn that takes an unisolated
  child clip off the axes (`spatial.clip_requires_isolation`). A refused step changes nothing.

#### Aiming with `lookAt`

On a World Stage, `lookAt` sets the rotation from a target instead of `rotationDeg`:

```yaml
set:
  position: [0, 1.5, 3]
  lookAt:
    node: { compositionInstances: [], terminal: [judge] }
    offset: [0, 1.6, 0]
```

- **Target:** exactly one of `worldPoint` or `node`, a public Node of the same mounted Stage. A Node cannot
  aim at itself or its own children. A `node` target means its pivot. Only `node` accepts an
  `offset`, in the target's local space, so its scale and rotation carry the point.
- **Up:** `up` is a world direction, `[0, 1, 0]` by default. It keeps the view level.
- **Once:** the step points local -Z from where the Node's pivot lands after `resetAll`, `clear` and `set`, with the
  inherited Camera offset if `position` is not named. It reads the committed target, without motion in
  progress, ambient tracks, Controllers, Models or Reactive Drivers. Only the solved rotation is saved, so
  later movement of the target or a parent does not turn the Node.
- **Refused:** a target at the Node's own position (`spatial.look_at_coincident`), an `up` along the aim
  (`spatial.look_at_collinear_up`), a parent that cannot be inverted (`spatial.look_at_singular_parent`), and
  an aim that a check of the finished world transform does not confirm (`spatial.look_at_unsatisfied`).
  Nothing changes.
- **Cameras with a pivot:** a Camera looks from its local origin, so turning around a nonzero pivot can leave
  the target off center. The Editor shows a note. For exact framing, put the pivot on a parent Node and keep
  the Camera's own pivot at zero.

The derived preview samples the step from the authored Node and the earlier `set-stage-transform` steps
of the Scene. An aim also reads the earlier steps of its target and parents. It leaves out resolve hooks, saved overrides and Motion Tracks, and it needs one known
target.

### Setting a Camera lens

`set-camera-lens` changes the lens of one public Camera Node:

```yaml
- id: push-in
  type: set-camera-lens
  owner: active-room
  target: { slotId: main, address: { compositionInstances: [], terminal: [rig, close] } }
  set: { fovDeg: 28 }
  durationMs: 1200
  easing: ease-in-out
```

- **Change:** exactly one of `set`, with the one value that the Camera projection uses, or `clear: true`:

  | Projection | Value | Range |
  | --- | --- | --- |
  | `canvas-2d` | `zoom` | above 0 |
  | `perspective-3d` | `fovDeg`, vertical degrees | above 0, below 180 |
  | `orthographic-3d` | `verticalSize`, meters | above 0 |

- **Target:** found as for `set-stage-transform`. Every output that uses the Camera shows the change. The
  Camera need not be selected, so a step can prepare it first.
- **Timing, saving, takeover and equal values** follow `set-stage-transform`. `lens` is a channel of its own:
  a later lens change leaves a running move alone, and the reverse.
- **Refused:** a Node without a Camera (`spatial.invalid_lens_target`), another projection's value
  (`spatial.camera_lens_projection_mismatch`) and a value out of range (`spatial.invalid_camera_lens`). A
  refused step changes nothing, including a transform in the same step.
- The [inherited Camera](../architecture/SPATIAL_STAGE_CONTRACTS.md#inherited-camera) offset stays. A Stage
  Controller zoom or field of view applies over the lens and is never saved.

The derived preview samples the lens from the authored Camera and the earlier steps of both types.

### Selecting a Camera

`set-stage-camera` chooses the Camera that one output of a mounted Stage shows. It never moves a Camera:

```yaml
- id: cut-to-witness
  type: set-stage-camera
  owner: active-room
  target: { slotId: main, output: monitor }
  selectionOwner: continuous
  camera: { compositionInstances: [], terminal: [rig, close] }
```

- **Target:** `owner` and `slotId` find the mounted Stage, as for `set-stage-transform`. `output` is a
  viewport ID or a surface name. Without it, the step targets the first authored viewport.
- **Change:** exactly one of `camera`, a public Camera Node of that Stage, or `clear: true`, which removes
  this selection owner's choice. The change is a cut, unless `durationMs` is above 0.
- **`selectionOwner`** sets how long the choice lasts, and which one wins. The default is `invocation`:

  | Value | Ends with | Mounts it accepts |
  | --- | --- | --- |
  | `invocation` | this Scene | any mount the Scene can reach |
  | `active-room` | the Room visit | Room and continuous |
  | `continuous` | `resetContinuous` | continuous |
  | `runtime-session` | the Session | Session |

  Unmounting the Stage ends every choice on it. See
  [Camera Selection](../architecture/SPATIAL_STAGE_CONTRACTS.md#output-names-and-camera-selection) for the
  order between owners.
- **Equal and hidden choices:** choosing the Camera that already shows still saves the choice, so a later
  change underneath cannot replace it. A choice below the winning one is saved without a new picture.
- **Blending:** the timing fields are those of
  [eased Composition Inputs](#easing-composition-inputs). The choice is saved when the step starts. The
  picture moves from the view on screen, also in the middle of another blend, to the live position, turn and
  lens of the chosen Camera. A moving target Camera is followed. A new choice replaces only the blend of
  its own output. `clear: true` blends to the choice underneath.
- **No blend:** the step cuts and does not wait when the winning Camera stays the same, when nothing shows
  the output, or while a Room navigation moves it. Perspective and orthographic Cameras also cut, with the
  warning `spatial.camera_blend_projection_incompatible`. On Canvas, a blend that would turn an unflattened
  child clip fails with `spatial.clip_requires_isolation`.
- **During a blend:** clicks hit what the picture shows, and the Stage's sounds follow it. `await` does not
  block input. In Room Exploration, a press on a visible target activates it and the blend runs on. Any
  other primary press skips the blend, as it skips other motion. `activeCamera` gaze uses the chosen Camera from the start.
- An isolated Scene cannot reach a continuous Stage of the Room.

### Stage playback

Choose **Stage playback**, select the presentation owner, then pick a mount slot and node.
The picker includes nested Composition instances. Each command applies immediately to the
selected visual unless an optional `wait` (`completion`, `loop`, `position`, or `marker`)
is attached. A later `wait` Event with `waitKind: playback` can also wait on a Stage
occurrence or an earlier `play-video` Event. [Stage playback controls](ANIMATION.md#stage-playback-controls)
describes the actions, marker seeking, wait-conflict rejection, and `cancel-waits` semantics
shared with Lua. For example, this Event seeks five seconds into the clip
on the left screen.

```yaml
type: stage-playback
owner: active-room
target:
  slotId: wall
  address:
    compositionInstances: [[left]]
    terminal: [screen]
command: { action: seek, timeMs: 5000 }
```

### Stage impulses

`inject-stage-impulse` targets a mounted Stage Node by owner, slot and address. A
`simulation` impulse disturbs a Simulation Surface at local UV coordinates. A `spring`
impulse adds velocity to a ReactiveSpring channel. See [Local pointer and Spatial
Impulses](../architecture/SPATIAL_STAGE_CONTRACTS.md#local-pointer-and-spatial-impulses)
for the payload fields. Semantic Skip omits these disposable cues.

### Audio Filter

An `audio-filter` Event declares or clears one owner-scoped filter on an Audio Purpose bus
or an owner-qualified desired loop. It is immediate orchestration; `fadeMs` is a nonblocking
DSP parameter transition, not an Event duration or completion wait. The declaration's owner
uses the normal Scene presentation ownership selector (`invocation`, `active-room`,
`runtime-session`). For example, a Scene can temporarily muffle the Session's music:

```yaml
type: audio-filter
owner: invocation
action: upsert
target:
  kind: instance
  instanceId: background-music
  instanceOwner: session
filterKind: low-pass
params:
  cutoffHz: 400
  order: 4
  wet: 1
fadeMs: 250
```

Bus targets have `kind: bus` and `purpose: music | ambience | voice | sound-effect`.
Instance targets accept `scene`, `dialogue`, `current-room`, `session`, or `room`
(`instanceRoom` required for named Room). Omit `instanceOwner` to target the declaring owner;
`background-music` defaults to Session. Instance targets may precede the actual playback.
Use `action: remove`, `filterKind: all` or a specific kind, and omit `params` to clear
only this owner's declaration. The next active owner's parameters (or dry audio) become effective.
See [Audio DSP architecture](../adr/0012-audio-dsp-looping-and-speech-reactivity.md) for
the filter parameters and owner precedence.

The Scene inspector exposes playback start offsets for Play and Fade In, and
the inherited, full-asset or custom loop range for desired-loop Audio Cues.
Changing the action away from playback removes the start offset; switching to
one-shot removes the loop override. These are ordinary undoable Scene edits.

### Stage Activity

`run-stage-activity` targets a standalone viewport Stage with exactly one primary Controller declaring
an `activityContract`. Its `inputs` map binds named contract inputs to a `literal`, `globalProperty`
reference, or `sceneInput` ID. Its `outcomes` map binds each declared outcome to a `targetStepId`
and, for scalar payloads, an optional `payloadProperty` Global Property reference. `onCancel`
is required when cancellation is allowed; `onFault` is optional. An optional normalized `bounds`
rectangle specifies the activity viewport. The activity is not a skippable wait.

When the primary Controller sets `hudLayout`, that Layout opens over the Activity by itself. `showHud: false`
starts the Activity without it. The Scene editor shows the inherited Layout and a link to it; the Scene never
repeats its ID. See [Activity overlays](../ui/LAYOUT_MOUNTS.md#activity-overlays).

The Scene editor filters the Activity Stage selector to Stages with exactly one
Activity contract and exposes compatible literal, Global Property, and Scene-input
sources. Outcome targets and cancel/fault targets select enabled runtime Events (not
editor-only Comments). A contract change is reconciled explicitly with **Sync Activity
contract**. A newly configured branch prefers the next enabled runtime Event; if no
such Event exists, the author must select a continuation instead of implicitly looping.
The Mount Stage and Unmount Stage event editors expose the owner and slot; Mount Stage
also exposes Stage, order, normalized viewport bounds, visibility, input admission and
modal-activity policy. All are Scene-owned undoable edits.

The primary Controller receives evaluated inputs in `on_mount(ctx, inputs)` and can
read them again through `ctx.inputs`. Only that Controller may settle the invocation
with `ctx:finish(outcome, payload)` or `ctx:cancel()`. Settlement is buffered until
the callback returns successfully; a fault discards the buffered request. All Stage
Controllers remain read-only while the activity is active. Replay records semantic
settlements with their evaluated inputs, not ephemeral mount or blocker handles.

The runtime settles an outer transaction at a resumable pre-entry cursor before installing the
activity blocker. A save taken during the activity retains that pre-entry checkpoint; restore
re-enters from the cursor rather than replaying preceding Scene events. The active blocker is
never serialized. Headless tests supply `stage-activity-outcome` with `outcome`, optional `payload`,
and optional `expectInputs` (exact evaluated input mapping), through the same outcome settlement
path as live activity completion.

Timeline placement does not turn Scene into a graph or reorder semantic execution. Runtime starts
Events in authored order. Non-blocking operations may remain in presentation realization after the
Event cursor advances; explicit completion dependencies are the authored vocabulary for constraining
later work that must wait for earlier operation completion. The editor may render the ordered Events
as tracks and overlapping clips without introducing author-visible handlers or edges.

A Scene frame holds the mutable Event cursor, Stage-initialization state, bound typed inputs, the last
returned child Outcome, and wait/correlation state. `call-scene` and `call-dialogue` push a child frame
and resume the caller at its explicit next position after Return. Scene calls are runtime-depth
bounded so data-dependent recursion cannot exhaust the native stack or grow the Flow stack without
limit.

Gameplay mutation is deliberately split from orchestration. `gameplay-effect-batch` is an immediate,
typed transaction over admitted semantic Property, Character/Interactable Location and state, Trait,
and Interactable quantity operations. Runtime validates and applies the whole batch against staged Session state,
then publishes that state only if every operation succeeds; a failed operation therefore cannot leak
an earlier mutation from the same batch. `runtime-world-transaction` uses the same copy-on-commit
boundary for creation, configuration replacement/clearing, exit retargeting, and instance destruction,
while keeping those structural operations out of ordinary effect batches. Both paths use the canonical
Runtime World / command-gateway semantics and capability groups used by gameplay Lua rather than a
Scene-specific mutation implementation. A later Event failure never rolls back an already committed
earlier Event.

`directed-room-change` and `navigation-attempt` are orchestration Events, not transaction members.
Directed change runs the canonical Room leave/enter lifecycle while treating guard false results as
diagnostic-only, then returns to the same Scene invocation at its already-advanced Event cursor.
Navigation Attempt remains guard-gated and names an eligible Current-Room exit; rejection likewise
returns to the caller Scene without changing Current Room. Because the Scene frame stays alive across
the child Room-transition frame, inherited Stage follows the newly committed Current Room while an
explicit `staged-room` Stage remains bound to its authored Room. `call-interaction` similarly invokes
the ordinary typed Interaction matcher/program as a child and resumes the same Scene invocation.

When a Dialogue called by a Scene executes `handoff`, that exact Dialogue invocation becomes suspended
immediately before the Scene in the Flow stack and the Scene resumes at the sequential Event already
following `call-dialogue`. `resume-dialogue` is the only Scene Event that cooperatively returns control to
that suspended invocation. It matches engine-owned frame identity rather than an authored routing ID,
advances the Scene cursor before resuming, and may be used repeatedly with subsequent Handoffs. Scene
termination or tail replacement discards its suspended handed-off Dialogue rather than leaving an
unreachable child invocation alive.

Every Scene has exactly one explicit terminal action. `Return` resumes a valid caller and may carry one
Outcome declared by the returning Scene. `Continue/Replace Scene` and `Continue/Replace Dialogue`
tail-replace the current invocation while preserving its original return destination. `Release to
Exploration` clears foreground Flow and resumes the existing Current Room; it is invalid when no
Current Room exists. `Complete Game` marks the playthrough complete, ends the Runtime Session's
foreground execution, and causes the host shell to return to the title/start screen without the
ordinary unsaved-progress confirmation. There is no implicit Scene fallthrough and Scene does not use
the generic Flow `End` target.

Scene inputs are named, typed (`boolean`, `integer`, `number`, or `string`), optionally nullable, and
may declare defaults. Calls and Scene-to-Scene Continue bind inputs explicitly. A direct project
Scene entrypoint therefore requires every non-nullable input to have a default. Outcomes are named
declarations local to the Scene and are valid only on Return.

`start-detached-scene` records an explicit `flow`, `active-room`, or `runtime-session` owner and enters
the engine's deterministic deferred-command FIFO rather than recursively re-entering execution. The
launch is non-awaited: the foreground Flow advances independently while each detached invocation owns
its own Flow stack and blocker state over the same authoritative Runtime Session. Duration waits are
therefore allowed and advance independently. Detached targets are validated as background-safe: they
cannot capture exclusive player input, yield Lua, await foreground presentation/audio completion, or
handoff into foreground-only Dialogue/terminal control. Active-Room ownership additionally requires a
Current Room. Flow-owned work is cancelled when its initiating Flow ends; Active-Room work is cancelled
when that Room visit ends; Runtime-Session work lives until session termination. Detached launches
share the runtime command budget and deterministic ordering rules. Reconstructible detached work is
checkpointed with its Flow stack, logical blocker, owner, and Execution Provenance; active causal
presentation/audio work and suspended Lua remain checkpoint barriers. Broader presentation/audio
lifetime orchestration remains governed by the subsystem ownership contracts described below.

## Invocation Stage

Every Scene invocation selects exactly one Stage before executing its first runtime Event:

- `inherited` leaves the caller's current presentation visible and layers Scene-owned changes over it;
- `staged-room` resolves a Room as a visual composition template without changing Current Room,
  Character/Interactable Location, Active Room Context, navigation, or Room lifecycle;
- `blank` replaces world presentation with an authored background and optional Layout without
  requiring any Current Room.

Staged Room resolution intentionally exposes no exploration Hotspots or eligible Interaction
subjects and does not execute the Room composition/lifecycle hook surface. The Room's mounted Stages,
with their cast, Interactable occurrences, Layouts and cameras, are reused as visual composition.

Stage presentation belongs to the Scene invocation. Staged actors, props, environments, backgrounds,
and Layouts are rewritten to stable owner-qualified occurrence identities derived from the Flow frame
plus their semantic occurrence key. A nested child Scene therefore overlays its caller; when the child
returns, its owner disappears and the unchanged caller Stage is projected again. Staging never creates
or moves Gameplay Instances.

## Presentation actions and transition terminology

A Scene is an ordered program of engine actions. It is not itself a visual transition, and the word
`Transition` does not mean transferring execution from one `SceneDefinition` to another. Scene-to-
Scene execution transfer is controlled by branches, child calls, detached launches, and the Scene's
typed terminal action.

Current presentation-changing Scene actions include:

- `set-background`, which selects a new background and carries a local `none`, `fade`, or `cut` visual
  policy plus duration, wait-for-completion, and skippable fields. A background color behind
  a fitted raster occupies a separate node so each node has one drawable.
- [StagePlayback](#stage-playback), which controls the current visual on one mounted node.
- `actor-cue`, which changes one actor slot and carries a local `none`, `fade`, or `slide` visual policy
  plus duration, wait-for-completion, and skippable fields;
- `set-layout`, which shows, hides, or swaps one logical Layout slot and carries `none` or `fade` plus
  duration, wait-for-completion, and skippable fields; the referenced Layout and mounted policy
  determine the runtime presentation plane;
- `transition-group`, which contains one or more closed presentation mutations and defines one exact
  atomic target.

`audio-cue` uses the semantic audio contract rather than a mixer channel. Each cue declares Purpose,
desired-loop versus one-shot lifetime, Pause Policy, gain and stereo pan, optional admitted Pan
Source, causality/synchronization, and skip behavior. Desired Music/Ambience additionally declares a
stable instance ID and optional replacement group; it becomes reconstructible Desired Presentation
State and cannot wait for decoder completion. The cue data contract accepts optional integer
`startMs` on playback actions and optional `loopRange` on desired-loop cues: `inherit` (default),
`full`, or explicit `{ startMs, endMs }`. Initial offset is not saved; the override is saved.
One-shot Voice and Sound Effect cues may be causal,
awaited/synchronized, disposable, or explicitly play-on-skip as admitted by validation. UI Sound is
always disposable, unscaled, and cannot control gameplay.

Every presentation-capable Scene Event also selects its lifetime owner explicitly: `invocation`,
`active-room`, or `runtime-session`. Invocation ownership is the default authoring choice and is the
only lifetime implicitly tied to the Scene frame. Active-Room ownership requires a Current Room and
survives Scene return until that Room visit ends. Runtime-Session ownership survives both Scene and
Room changes until session termination. Audio, actors, backgrounds, Layout Mounts, Material Parameters,
and postprocess intent never transfer between these owners implicitly; longer-lived intent must select
the longer-lived owner when it is authored. Invocation cancellation removes invocation-owned desired
state and realization while owner-qualified Room/Session intent remains governed by those subsystem
lifetimes.

`play-video` plays a synchronized cinematic Video Asset once with
`owner: "invocation"`, `audioSource: "embedded"`, `volume: 1`, `muted: false`,
`backgroundAudioMix: "pause"`, `waitForCompletion: true`, `fit: "fit"`, `targetRect: null`,
`background: "#000000"`, `skipPolicy: "always"`, `allowPlayerControls: true`, and `order: 0` by default.
Setting `audioSource: "external"` requires an `audioAsset` reference resolved independently via
locale fallback so dubbed audio tracks share one prepared picture. Background audio mixing supports
`pause`, `duck`, and `continue` (composed as `Pause > Duck > Continue` across concurrent
cinematics) and restores prior playback and levels on completion, skip, failure, or owner teardown.
Supports `fit`/`fill`/`stretch`, optional normalized `targetRect`, hex color or `null` transparent
`background`, `skipPolicy` (`"always"` / `"after-viewed"` / `"never"` backed by `Player Profile`
viewing history), and `allowPlayerControls`. Movies may overlap: a higher `order` draws in front, and
`owner` accepts `active-room` or `runtime-session` for a movie that outlives its Scene. Blocking playback defers save requests
until the next Checkpoint Boundary. With `waitForCompletion: false` the movie runs alongside later
Events, permits otherwise valid checkpoints, and resumes at its saved position after Save, Load or
Rollback. A later `video-playback` Event targets an
earlier enabled `play-video` Event by `eventId` to issue transport (`play`, `pause`, `resume`,
`stop`, `restart`, `cancel-waits`), clip-relative time/frame/marker seeks, speed `(0, 64]`, loop,
clip range, or audio volume/mute controls with an optional `wait` (`completion`, `loop`,
`position`, or `marker`). See [Cinematic playback](../runtime/CINEMATIC_PLAYBACK.md).

Scene `Wait` Events use typed, reconstructible semantic targets. Besides duration and semantic input,
a Scene may wait on a pure condition, the exact finite presentation operation started by an earlier
Event ID, the exact one-shot audio operation started by an earlier Audio Cue Event ID, a Stage or
video `playback` point, a named `composition-signal`, or an exact Layout Signal. Layout Signal waits capture the mounted Layout owner, logical slot, concrete mount
occurrence, and signal ID; a signal from a replacement mount or different owner cannot wake the wait.
Reaching a Layout Signal wait connects that declared signal to the exact current Mount before the
settled publication is exposed, so a Scene-authored `set-layout` does not need a separate signal-
connection field. The connection remains part of reconstructible Mount intent for checkpoints; restore
allocates a fresh Mount occurrence and reconstructs the wait against that occurrence.
Operation/audio waits correlate through the earlier Scene Event identity rather than exposing backend
handles to authoring. Pure-condition waits re-evaluate through the normal primitive evaluator when
runtime state changes. These waits keep their semantic target on the Scene cursor while the ordinary
Flow blocker remains serializable, so checkpoints reconstruct the wait without saving adapter state.

There is no standalone Transition Event. A group never consumes earlier or later Scene Events.

The grouped authoring contract is conceptually:

```text
TransitionGroup(dissolve, 500 ms, wait) {
    SetBackground(courtyard)
    ActorCue(alice, show at left)
    SetLayout(rain-overlay)
}
```

The initial child vocabulary is closed to background set/clear, actor cue, and participating Layout
set/hide/swap mutations. Children cannot wait, change Flow, run Lua, issue external requests, or carry
other side effects. Layout children must resolve to `WorldOverlay`; `GameUi`, ActiveText, menus,
modals, debug UI, and letterbox bars are excluded. Background and actor children participate in
`WorldBackground` and `WorldContent` respectively.

`cut` is immediate and requires zero duration, no wait, and no color. `fade` and `dissolve` require a
positive duration; `dissolve` accepts no color. Every child has a stable group-local ID, and the group
must contain at least one child. Validation builds a temporary target and commits nothing on failure.

The compiled contract is `TransitionGroupInstruction`. Shared finite-operation contracts bind an
accepted animated group to a typed world-composition target, gameplay clock, skippable policy,
source/target `PresentationSnapshotRevision` values, optional exact Flow completion ownership, and
checkpoint class. Non-awaited work is disposable; awaited work is causal. Runtime commits and
publishes the complete target first, then the presentation coordinator delivers the revision-bound
operation to the world backend. The barrier remains active until the backend publishes the exact
terminal acknowledgement.

Standalone finite presentation policies use the same strict timing rules. `none` and background
`cut` require zero duration and cannot wait. Background `fade`, actor `fade`/`slide`, and Layout
`fade` require positive duration. Actor `slide` is valid only for show, hide, and move. The background
action's `color` is durable target content, not a transition fade color. Compiled instructions retain
duration, exact presentation-wait intent, and skippability. Background cross-fade, actor fade/slide,
and Layout fade use the same coordinator lifecycle as grouped transitions. Same-target replacement
supersedes only that background, actor key, or mounted Layout key; different actor/Layout identities
may remain active concurrently. Skip, reset, owner termination, or project reload discards transient
realization and leaves the already-published target authoritative.

Fast-forward is a semantic runtime operation rather than accelerated wall-clock playback. It crosses
Scene Events in authored order, applies gameplay/world mutations exactly once, resolves Scene Text
without waiting for reveal/input, settles skippable logical waits and finite presentation at their
already-published target, and suppresses one-shot audio whose skip policy says not to play. It stops
at choices, non-skippable waits, non-skippable finite operations, opaque/suspended Lua, and other
causal work that cannot be settled without an external completion. Preview uses the same runtime
input after first asking the presentation coordinator to snap any already-active skippable finite
operation and dispatch its exact terminal acknowledgement; it does not simulate skipping by issuing
fixed-rate ticks.

## Authoring, compiled, and state disposition

- **Authoring:** collection-specific Scene record with typed inputs and Outcomes, one explicit Stage,
  strict ordered Events, Event timeline metadata/completion dependencies, and one explicit terminal
  action.
- **Compiled:** immutable `SceneDefinition` plus `SceneProgram.events`; each compiled Event wraps one
  typed instruction with its stable ID, timeline metadata, and completion dependencies.
- **Mutable:** Scene `FlowFrame`, Stage initialization, actor/presentation state, logical waits,
  optional exact Dialogue handoff/retained-UI identity, detached Flow contexts, engine-owned
  Execution Provenance, and invocation-local execution data in `SessionState`; the Scene definition
  itself has no Property/Trait state.
- **Tooling only:** comments, selected Event, scrub position/playback state, categories, tags, colors,
  and sort keys. Authored track/start/duration values are contract data, not editor-only annotations.

Conditions and Lua text expressions are synchronous. RunLua may yield through an engine-owned handle
bound to the Scene frame. Lua coroutine state is never saved. Autosaves occur only at compiler-marked
safe points.

Execution Provenance is generated only by the runtime. Every active or historical Flow invocation has
a runtime identity plus parent, causal root, relationship (`root`, `call`, `continue`, `detached`,
`interaction`, or `navigation`), optional source identity, and lifecycle state. Authors and compiled
Project data cannot provide or override those identities. A child call suspends its caller; return
completes the child and resumes the caller; Continue/Replace completes the replaced invocation while
retaining it as the causal source and inheriting its parent/root; detached work records its initiating
source without becoming foreground control.

Scene failure is fail-stop at the current Event: the cursor is not advanced and already-committed
earlier Events remain committed. Awaited child/operation failures propagate through the owning Flow.
A detached failure marks that detached invocation failed and removes only that branch; it does not
fault or rewind the foreground Flow. Cancellation records cancellation rather than manufacturing a
successful return Outcome.

Checkpoint projection includes reconstructible detached Flow stacks, logical input/duration blockers,
Scene/Dialogue cursors and handoffs, invocation-owned desired presentation, and Execution Provenance.
Frame and provenance identities are remapped atomically during restore while preserving causal
relationships. Active finite presentation/audio operations and suspended Lua remain checkpoint
barriers; decoder/backend progress is never serialized. Completed safe-point Events and Dialogue
Handoffs request deferred autosave only after their semantic state is committed.

## Authoring implementation

The authoritative Scene authoring boundary lives in
`editor/src/shared/project-schema/authoring-scenes.ts`. A Scene record contains its display name, one
Stage (`inherited`, `staged-room`, or `blank`), typed input and Outcome declarations, a non-empty
ordered Event sequence, and one explicit typed terminal action. Preview selection and scrub/play state are not serialized into Scene data.

Every Event operation is a strict discriminated-union member. An Event stores only fields valid for its type;
unknown fields and payloads belonging to another variant are rejected at every nested boundary.
Changing an Event type creates a fresh payload for the new type instead of retaining hidden inactive
payloads. Conditions, effects, waits, and autosave-safe-point flags are represented only on variants
where they are meaningful.

The editor supports Stage configuration, ordered creation, selection, duplication, deletion,
reordering, type replacement, variant-specific editing, track/start/duration editing, completion
dependencies, overlapping clip visualization, scrubbing, timeline playback, input/Outcome and
terminal editing, Scene-call input bindings, detached ownership, diagnostics, undo/redo, and a derived Scene preview. The preview receives its selected Event
and derived timeline data from editor state and emits `noveltea.scene-preview`; it does not mutate or
annotate the authoring record with transient playback state.

Scene edits publish through `scene.replaceData`. The command checks the shape of the complete
payload before replacing `/scenes/{sceneId}/data`. Native validation checks references, waits and
branches.

## Implementation files

```text
editor/src/shared/project-schema/authoring-scenes.ts
editor/src/shared/project-schema/scene-project.ts
editor/src/renderer/project/scene-operations.ts
editor/src/renderer/editors/scenes/SceneEditor.tsx
tools/project_authoring/dialogue_scene_semantics.cpp
tools/project_authoring/native_authoring_programs.cpp
engine/src/core/compiled_project_codec/scene_decoder.cpp
engine/src/runtime/runtime_executor.cpp
editor/src/renderer/test/authoring-scenes.test.ts
editor/src/renderer/test/scene-operations.test.ts
editor/src/renderer/test/scene-editor.test.tsx
```

## Non-goals

Tracks are an editor/timeline view over one ordered Event sequence; they are not parallel
program counters, keyframe handlers, or a general graph VM.
