# Animation and Tweening

## Purpose

NovelTea retains a reusable tween facility for presentation realization. Fades, actor transforms,
Layout effects, ActiveText effects, material parameters, and similar visual behavior should share
interpolation and easing infrastructure rather than each implementing private timing math.

Tweening is not a second presentation lifecycle system. `PresentationCoordinator` remains the sole
owner of semantic finite-operation identity, target replacement, checkpoint barriers, cancellation,
and terminal acknowledgement. Runtime/session state remains the sole owner of durable gameplay truth.

## Placement

The public interpolation primitive is `noveltea::animation::TweenService` in
`engine/include/noveltea/animation/tween_service.hpp`. It is an engine animation-layer utility, not a
core-domain service and not an `Engine`-global broker.

Each realization backend owns the service instances it needs. `StageTransitionBackend` currently owns
one instance for the gameplay clock and one for the unscaled-presentation clock. This arrangement
means gameplay-paused animation freezes without pausing menu/UI animation, while no string owner or
global channel registry is required.

Future realization backends may own their own instances when their lifetime and clock policy differ:

- ActiveText finite reveal/fade realization may use a service owned by its playback/render backend;
- actor-local idle, emphasis, shake, tint, scale, or material effects may use tracks owned by the world
  or actor realization backend;
- mounted Layout entrance/exit effects may use tracks owned by Layout realization;
- procedural glyph waves and continuously evaluated shader effects may reuse easing/sample helpers
  but should not allocate one coordinator operation per glyph or frame;
- audio ramps may continue using the audio backend's native ramping unless a shared scalar track gives
  a concrete benefit.

Do not create one application-wide tween service. Backend-local ownership keeps reset, device rebuild,
clock selection, and resource lifetime aligned with the realization that consumes the values.

## Service contract

`TweenService` exposes opaque `TweenHandle` values and retains scalar samples internally. A caller
starts a typed `ScalarTweenSpec`, advances the owning service with an explicit duration, samples the
current value, and releases or cancels the handle. The service validates finite endpoints and
non-negative durations that fit signed 64-bit nanoseconds. It rejects larger durations with
`animation.tween_spec_invalid`; negative advances do nothing and arbitrarily large positive
microsecond advances saturate at the exact endpoint.

The boundary deliberately excludes:

- references or pointers to caller-owned mutable values;
- string owner IDs or string channels;
- public completion callbacks;
- gameplay commands, Flow continuation, checkpoint mutation, or presentation acknowledgement;
- serialization of handles, elapsed time, Twink objects, or interpolation samples.

A backend polls `ScalarTweenSample::completed` and then emits its own typed acknowledgement through the
coordinator-owned operation contract. Reset/load/project replacement cancels backend tracks and
reconstructs realization from current desired state.

## Twink integration

Twink v0.2.0 is a mandatory private dependency of the engine animation layer. NovelTea explicitly
maps its own 31 `TweenEasing` presets to Twink presets, so Twink types do not leak into public engine
APIs. Each retained track owns a pure `Tween<double>` definition and one canonical nanosecond
playhead. The definition supplies the scalar sample and raw normalized progress; completion is an
exact playhead comparison. This uses pure evaluation rather than `ValueTween` because its
`update` rejects elapsed-plus-delta overflow before clamping and exposes no exact remaining time;
NovelTea must saturate even a maximum signed microsecond advance on an almost-complete track.
Clamping before conversion and addition preserves that contract without a second clock.

The public sample remains a float. Interpolation in double preserves easing overshoot within the
representable float range and saturates only results outside that range to the signed finite float
limit. Zero-duration tracks immediately sample the destination. Completed tracks retain their
endpoint until release; cancel and release remove storage immediately, and reset invalidates
all handles without reusing their identities.

NovelTea source-builds the pinned Twink commit so the dependency receives the no-exceptions/no-RTTI
compiler policy. Local Twink development can use CMake's standard
`FETCHCONTENT_SOURCE_DIR_TWINK=/path/to/twink` override without adding a second dependency mode.

The engine links only `twink::evaluation` and its transitive `twink::math`; it does not link the
Player/Manager component. There are no borrowed backend pointers, completion callbacks, or
deferred retirement steps. The presentation coordinator remains the sole semantic operation
authority. Domain Reactive Drivers privately use only `twink::math` for their Disposable
solvers; see [Reactive Drivers](../architecture/SPATIAL_STAGE_CONTRACTS.md#reactive-drivers)
for their clock, constraint and state contract. Motion Track evaluation is unchanged here.

## Current use

`StageTransitionBackend` uses linear `0..1` tracks for complete world transitions and targeted
background, actor, and Layout operations. Rendering maps the sampled scalar to opacity, rectangle
interpolation, and transition composite progress. The backend advances each track from the operation's
declared gameplay or unscaled-presentation clock and reports completion through the existing typed
presentation acknowledgement path.

Finite named-motion operations use the same coordinator/tween lifetime. Their scalar is a semantic
playhead over a prepared named motion rather than an opacity/geometry interpolation. `PlayMotion`
overrides only the realized sample for one exact occurrence; `TransitionMotion` samples a temporary
motion over an already-committed target revision. The authored endpoint plus one successful final
composition is the completion condition. Operation-local samples never replace the immutable
snapshot or the occurrence's long-lived epoch, and transient occurrence controls are blocked while a
finite motion owns that occurrence.

## Raster Animation realization

The [Animation resource](../engine/ANIMATION.md) selects static image or sprite-sequence Visuals on
Room Environments, Interactables, and Character layers. These are the canonical Phase 1 presentation
inputs; retired sprite/image compatibility fields are not dual-read. Realization reuses mandatory Asset publication, `AssetWorldPresentationResourceResolver`,
retained texture/Material leases, and the raster quad/Engine2D Material path.

`StagePresentationBackend` owns occurrence-local epochs. A Visual's explicit playback policy selects
its clock/rate/repetition/initial marker; otherwise the Environment's clock or gameplay time applies.
Character raster identity includes the actor occurrence and stable layer ID, unlike actor-wide idle
and automatic-clip epochs. Explicit clip Visual overrides sample at frame-local choreography time;
omitted Visual overrides retain the underlying animated sample. Compatibility includes selected Animation/motion, logical canvas,
ordered semantic frame IDs/durations, playback policy, and resolved initial-marker/loop-boundary times. Compatible unchanged occurrences retain phase across
snapshot republishes and focused prepared-publication swaps. Viewport-only rebuilds retain each
revision's own playback epoch and pause/seek anchors; a failed resize leaves all retained revisions
and control state unchanged. Incompatible selections in retained
predecessor/current revisions have separate anchors so realizing one cannot restart the other.
Replacement starts at semantic start/initial marker; reset/load/backend reconstruction discards epochs. Phase,
frame index, and elapsed time never enter the immutable snapshot or Session/Save state.

Focused candidate preparation copies only compatible epochs of currently live occurrences; a failed
candidate cannot mutate the published backend. Transient pause/seek anchors are part of compatible raster occurrence epochs and transfer with them;
reset/reconstruction discards them. Typed backend occurrence controls and frame introspection never
mutate snapshots. Frame boundaries use explicit millisecond durations (the playhead may be fractional),
including valid one-frame motions; once playback clamps to the last sample. A marker-bounded loop
plays its intro once and wraps at the exclusive loop endpoint, without changing frame durations. Policy details and
admitted Character choreography boundaries are owned by [Animation](../engine/ANIMATION.md). This tracer introduces no second renderer, clock, cache, or
finite-operation lifecycle.

Finite named-motion startup extends mandatory publication rather than resolving Asset data on demand
inside rendering. The exact committed target revision supplies occurrence identity and underlying
desired state; the selected temporary motion contributes its frame closure to the same mandatory
lease transaction before backend delivery. Missing motions or failed realization terminate the
coordinated operation through typed failure, while the durable target snapshot remains authoritative.

## Persistence and diagnostics

Tween state is disposable realization. Saves and checkpoints contain committed desired targets and
stable logical state, never tween handles or Twink internals. Invalid tween specifications return
`animation.tween_spec_invalid`; a realization backend that loses an expected track reports a
backend-domain diagnostic and terminates the affected coordinated operation rather than silently
continuing.
