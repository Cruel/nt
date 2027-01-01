# Motion Track

A Motion Track defines a deterministic pose function of an absolute time, distinct from
raster Animation resources. See [spatial Stage contracts](../architecture/SPATIAL_STAGE_CONTRACTS.md)
for transform ordering and [ADR 0005](../adr/0005-declarative-motion-and-composition-contracts.md)
for the ownership decisions.

## Authoring and compiled identity

A reusable record lives at `records/motion-tracks/<id>.yaml`. For example:

```yaml
id: gentle-bob
label: Gentle bob
data:
  durationMs: 2000
  loop: loop
  blend: additive
  root:
    type: oscillate
    durationMs: 2000
    target: self
    kind: vertical
    amplitude: 5
    periodMs: 2000
```

Inline tracks use `data.motionTracks` on a Stage or Composition. Each entry has an
owner-local `id` and the same fields as standalone `data`. Inline targets are
nonempty arrays of local Stage Node IDs, e.g. `[character, body]`. Standalone tracks
may instead target `self`, or a descendant path relative to the binding root.
The compiled project carries standalone `motionTracks` and inline `motionTracks`
on their owners; IDs are scoped accordingly. Empty motion collections are omitted
from the Save Contract. The root segment duration matches the track duration.

## Timing and channels

Track and segment time values are integer milliseconds. The canonical authoring
schema is [authoring-motion-tracks.ts](../../editor/src/shared/project-schema/authoring-motion-tracks.ts);
the native decoder and [motion_track.hpp](../../engine/include/noveltea/core/motion_track.hpp)
define the typed domain boundary.

- `keyframes` uses a target, property, and ordered `frames` containing `timeMs`,
  `value`, and optional outgoing `easing`. Material channels also name the
  `parameter`. Rotation values are Euler degrees in the source and become
  quaternions for domain evaluation. A material color uses an RGBA object.
  A Model Node keyframe additionally sets `modelNode` to a Model binding or
  unambiguous imported node name on the selected Stage Node's Model attachment.
  Only `position`, `rotationDeg` and `scale` are valid for this selector; all
  samples are local to the Model Node. Locked promoted roots and sheared rest
  matrices cannot be animated. A binding and name that resolve to the same node
  share one timeline channel, including overlap validation and terminal holds.
  Model morph lanes use `property: model-morph-weight` and the required
  `modelMorph` string selector instead of `modelNode`. Numeric samples address
  a logical morph binding or unambiguous imported target name and fan out to
  all its selected meshes. Replacement and additive lanes compose before
  disposable Controller writes, with the final weight clamped to [-4, 4].
  `stageParameter` lanes name a Compositing or Deformation setting by canonical path in
  `parameter`, such as `compositing.blurRadius`. `compositing.emission.tint` takes sRGB
  `[r, g, b]`, interpolates in linear light and requires replace blend. See
  [Attachment parameters](../architecture/SPATIAL_STAGE_CONTRACTS.md#attachment-parameters).
  `compositionInput` lanes target a Composition mount Node and name one of its inputs in
  `parameter`. See [Animated Composition Inputs](#animated-composition-inputs).
  Light lanes target a local World3D Light attachment. `lightColor` and
  `lightGroundColor` take `#rrggbb` values, decoded and interpolated in linear
  RGB. `lightIntensity`, `lightRange`, `lightInnerConeAngle` and
  `lightOuterConeAngle` take numeric values (angles in degrees).
  Ground color requires a hemisphere Light, range requires a point or spot
  Light, and cone angles require a spot Light. Final composition clamps RGB
  to its unit interval, intensity to nonnegative, range to at least 0.001,
  and cone angles to 0 <= inner <= outer < 90. A sampled degenerate spot
  shadow frustum temporarily disables shadow casting, not the authored flag.
  A committed terminal sample can retain a collapsed frustum in the desired
  Light state; shadow participation resumes whenever the evaluated frustum
  becomes valid again. Explicit authoring and gameplay Light patches continue
  to reject invalid shadow configurations.
- `sequence` and `parallel` contain ordered `children`; `stagger` additionally
  requires `stepMs` and may supply an ordered `targets` list with a single leaf.
- `wait` contributes its `durationMs` without writing a channel.
- `oscillate` has `kind` (`horizontal`, `vertical`, `scale`, `compositionInput`, or `parameter` with a numeric
  Compositing or Deformation path in `parameter`), `amplitude`, `periodMs`, optional `phaseOffsetMs`,
  `space` and `clock`. Viewport-relative units are preserved in sampled channels
  for the realization boundary. Scale oscillation must remain positive and nondegenerate
  at both extrema under the spatial transform validity contract.
- Named `markers` are metadata with optional scalar payloads and optional
  gameplay-routable `signal` names (`null` for visual-only annotations); compiled
  integer payloads retain their signed 64-bit type and floating payloads retain
  double precision. Pure pose evaluation and static scrub never dispatch signals.
- A marker-only track animates nothing. Its root is a `sequence` or `parallel` with `children: []`,
  and it needs at least one marker. No other group may be empty. Direct changes cannot take it over,
  so it ends by completion, Skip, cancellation or a `stage-motion` on the same target.

Defaults are once playback, replace blend, rate 1, gameplay clock, local oscillation
space, zero phase offset, and linear easing. The domain rejects invalid time, rate,
complexity, conflicting writers, invalid local node paths, and degenerate transform
samples. Additive opacity is an offset clamped after addition to the preceding layer;
numeric material channels add componentwise. Pivot and visibility are replace-only.

## Avatar choreography

- `characterExpression` keyframes name a Character Expression in `expression` and take weights
  in `[0, 1]`. Each Expression ID has its own channel. Replace sets that ID's weight, including
  clearing it with zero. Additive adds to its existing weight and clamps the result. At a bare
  VRM Model attachment, the selector is a preset or custom VRM expression name.
- `gazeEyeOffset` keyframes take `[yawDeg, pitchDeg]`. These offsets add to the eyes over the
  current gaze or VRMA `lookAt`. Each axis is limited to 60 degrees in either direction before
  VRM LookAt applies its RangeMap. Live playback uses the result for gaze-shift blinks.
- Both lanes use the keyed curve directly. Character Expression smoothing stays on the underlying
  resting expression. The keyed weights compose with Speech and blink in the visual pose, including
  mouth masks, VRM overrides, and binary VRM expressions.
- Avatar lanes can address a Model attachment directly or the authored Node that anchors a unique
  active `Stage.cast` entry. A mounted anchor with more than one active Character is an error.
  Scene `stage-motion` cues with avatar lanes require `persistence: transient`.

A `modelClip` segment takes `target`, `durationMs` and a `clipAsset` reference to a VRM Animation
Asset. It accepts a `clip` name (the first clip is used when omitted), `layer` 0 through 7,
`mode: override | additive`, `layerMask`, `loop: once | loop`, positive `playbackRate`, `weight` in
`[0, 1]`, and `fadeInMs` and `fadeOutMs` inside the segment duration. Defaults are layer 0, override,
once, rate and weight 1, and zero fade times. A Character resolves a named profile mask. A bare VRM
Model resolves a humanoid bone or Model Node name as the root of its mask.

Model Clips sample the timeline's local time. A once clip holds its final pose for the remainder of
its segment. For an overlapping crossfade, put the outgoing clip and a sequence containing the
incoming clip in parallel. Put a wait at the start of that sequence to place the incoming clip, and
give both clips fades that cover their overlap. Each sequence's duration is the sum of its children.
For a portable reel with local files, see [declarative model capture](../editor/CLI_RENDERING.md#declarative-model-capture).

### Prepared evaluation

NovelTea validates and expands the authored hierarchy once into immutable Twink
evaluation definitions. Twink supplies double-precision easing, typed keyframe
and analytic sine evaluation, channel scheduling and holds, playback mapping,
and ordered marker crossings. NovelTea retains channel identity and target
resolution, authored complexity and overlap diagnostics, quaternion SLERP and
additive transform composition, color/opacity clamping, visibility's interior
left-continuity, viewport-relative units, and gameplay signal routing.

The domain's prepared evaluator is copyable: copies share definitions, not
scratch buffers or clocks. The first sample reserves reusable channel output
storage and a Twink evaluation buffer. Subsequent successful seeks (including
reverse seeks and changes in channel presence) reuse that storage. The borrowed
sample view is only valid until the next evaluation or evaluator replacement.
Concurrent readers must each own a separate evaluator copy; the const sampling
interface does not make an individual evaluator's mutable scratch thread-safe.
The owning one-shot domain API remains available for infrequent callers.

Ambient realization retains compatible definitions and occurrence-local epochs
across snapshot updates; equal resolved authored tracks in a snapshot share
definitions except when Model Node resolution depends on the mounted occurrence.
Changed bindings or edited tracks are prepared anew. Finite operations
prepare at admission and retain the definition through completion or cancellation.
Resident editor timeline seeks use the same prepared pose path. No Twink playback
object or prepared representation is serialized.

Authored milliseconds convert to checked nanoseconds, retaining fractional
milliseconds to nanosecond precision with truncation toward zero. The authored
double playback rate is applied once before pure playback mapping, preserving
rates below Twink's fixed-point transport resolution. Very large loop coordinates
are reduced by the authored period before conversion; an overflowing scaled
coordinate fails with `motion.invalid_time` rather than producing a NaN phase.

Warmed prepared sampling performs no heap allocation, and neither does accumulating it into
retained samples for a track that targets its own Node.
`noveltea_reactive_driver_allocation_tests` checks both.

## Animated Composition Inputs

A track may animate a `number`, `vec2`, `vec3` or `color` input of a Composition mount. Keys use the
type of the input, and a color is an sRGB `{ r, g, b, a }` object that blends in linear light and only
replaces. A `number` input also accepts `oscillate` with `kind: compositionInput`.

```yaml
- type: keyframes
  durationMs: 2000
  target: [storm]
  property: compositionInput
  parameter: rain-intensity
  frames:
    - { timeMs: 0, value: 0.2 }
    - { timeMs: 2000, value: 1 }
```

- **Order:** a replace track applies over the saved override (or mount value or default), then an
  [easing](SCENE.md#easing-composition-inputs) or finite cue, then additive tracks. If an easing and a
  finite cue run on one input, the one that started last shows. The result feeds each binding at the authored layer of its parameter, so a
  saved override of that parameter and the Node's own tracks still apply on top.
- **Evaluation:** composing a Stage builds `MountedStage::input_routes`, a table of the bindings that read
  each animatable input. `resolve_stage_input_motion` writes only the dependent values into
  `StageEvaluationSamples::inputs`. The picture, static scrub and picking share it. It does nothing when
  no input is animated.
- **Range:** a value outside the range of a parameter is clamped at that parameter. Any binding to a blur
  radius reserves its whole legal range.
- **Commit:** a `commit` cue saves the final value as a desired input. This needs a mount that a Stage owns
  directly, as `set-composition-inputs` does. A `transient` cue leaves saved inputs unchanged.
- **Rejected:** a Composition cannot target its own inputs. `motion.input_playback_rate` rejects an input
  that reaches an entry's `playbackRate`, also through nesting, and points at the binding.
  `motion.input_translucent` rejects keys with alpha below 1 when the input reaches an emission tint or
  Light color.
- **Warnings:** `motion.binding_hidden` reports a binding that an enabled ambient replace track always
  covers. `motion.ease_returns_to_ambient` reports a Scene easing of an input or a transform
  channel that such a track covers, because the picture goes back to the track when the easing ends. It
  names the Node, the input or channel, and the entry.

## Live realization, Scene cues, and persistence

- **Ambient looping realization:** `StagePresentationBackend` evaluates authored and
  desired ambient/looping `Motion Track`s across `gameplay` and `unscaled` clocks
  (transforms, visibility, opacity, `Material Parameter`s, and viewport-relative
  analytic oscillation). Elapsed phase is strictly `Disposable` in occurrence-local
  epochs: compatible unchanged bindings retain phase across snapshot republishes,
  incompatible replacements and Save/Load/Rollback restart at phase `0`, and phase
  never enters save files, except for gameplay-clock tracks with Model Node
  channels: these publish and serialize their elapsed phase so a tracked
  Input Region reconstructs exactly. Unscaled bound Model Node tracks cannot
  write to gameplay-tracked Model ancestry. Ambient looping track markers never
  dispatch gameplay signals.
- **Ambient Motion Entries:** a Node lists up to 8 entries under `motion`, in order. Each has an ID that
  is unique on the Node, a `track`, and optional `enabled` and `playbackRate`:

  ```yaml
  motion:
    - id: flicker
      track: { kind: inline, id: lamp-flicker }
    - id: sway
      track: { kind: record, track: gentle-sway }
      playbackRate: 0.8
  ```

  An inline reference names a track of the Stage or Composition that owns the Node. A Composition
  binding addresses `motion.<id>.track`, `motion.<id>.enabled` or `motion.<id>.playbackRate`. The entry
  must exist, and may omit `track` only when a binding supplies it.
  Each entry has its own clock epoch and Model phase. On recompose, an entry with the same ID, track
  and rate keeps its phase, and only a changed entry restarts.
- **Layers and conflicts:** all replace layers apply before all additive layers for every property. Two
  replace tracks that write one channel in the same Stage or Composition are rejected with
  `motion.ambient_conflict` when both start enabled, even from different Nodes. A bound entry counts with
  the default of its input. If both become enabled at run time, the last in Node order, then list order,
  wins, and `StagePresentationBackend` warns once until the conflict ends.
  [ADR 0027](../adr/0027-animated-composition-inputs-and-ambient-motion-entries.md) explains the design.
- **Canonical `stage-motion` Scene cue:**
  - `mode: 'ambient'` (`action: 'set' | 'disable' | 'clear'`, `entry`, `track`, `enabled`,
    `playbackRate`) updates desired entries in `SessionState`. `set` requires `entry`, and overrides an
    authored entry or adds one within the limit of 8. Added entries follow the authored ones, by ID.
    `disable` and `clear` without `entry` affect every entry. Disabling an entry that the Node does not
    have changes nothing.
  - `mode: 'once'` (`persistence: 'commit' | 'transient'`, `await`, `skippable`,
    `clock`, `playbackRate`) lowers onto `PresentationCoordinator` and
    `StageTransitionBackend`. `commit` writes terminal transform values at admission
    while interpolating visually over `[0, duration]`; `transient` leaves desired
    state untouched.
  - Any finite `stage-motion` that is `await`ed or declares at least one marker with
    `signal != null` is classified as `CheckpointClass::CausalBarrier` until
    termination. Marker crossings evaluate over `(t_prev, t_curr]` (admitting `t = 0`
    on start) in `(timeMs, authoredOrder)` order; `Skip` dispatches remaining uncrossed
    markers before settle, whereas `PresentationOperationReplaced` cancels remaining
    uncrossed markers without dispatching them.
  - A later direct change of a target or descendant Node takes only the `position`, `rotation` or
    `scale` that it names out of a running track. The other channels, the markers and the wait
    continue. Losing the last channel replaces the operation. See
    [Channel ownership](../rendering/PRESENTATION_STATE_AND_TRANSITION_SPEC.md#channel-ownership).
  - Standalone `records/motion-tracks/` records referenced exclusively by Scene
    `stage-motion` cues are wired as `FeatureContractGraph` roots so packaging
    preserves them.
- **Character idle lowering:** Character `bob`, `sway`, and `pulse` idles lower onto
  analytic `oscillate` `Motion Track`s (`MotionSpace::Viewport`, `MotionBlend::Additive`,
  `MotionTrackLoop::Loop`) on Character sprite layers. The idle plays only when its Node has no
  ambient entry or desired motion override. It does not count toward the 8 entries. Disabling every entry
  of a Node that has none stops the idle, saved under the reserved entry ID `idle`.
- **Saving:** a `stageNodes` row (see [Saved state](../architecture/SPATIAL_STAGE_CONTRACTS.md#saved-state))
  maps the ID of each overridden entry to `{mode: "disabled"}` or
  `{mode: "track", track, enabled, playbackRate}`. Entries without an override are not saved.
  `modelMotionPhases` maps entry IDs to a phase that repeats the track and rate, and Load rejects a phase
  that no longer matches them.
