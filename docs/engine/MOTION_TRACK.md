# Motion Track

A Motion Track defines a deterministic pose function of an absolute time, distinct from
raster Animation resources. See [spatial Stage contracts](../architecture/SPATIAL_STAGE_CONTRACTS.md)
for transform ordering and [ADR 0005](../adr/0005-declarative-motion-and-composition-contracts.md)
for the Phase 2 ownership decisions.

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
- `sequence` and `parallel` contain ordered `children`; `stagger` additionally
  requires `stepMs` and may supply an ordered `targets` list with a single leaf.
- `oscillate` has `kind`, `amplitude`, `periodMs`, optional `phaseOffsetMs`,
  `space` and `clock`. Viewport-relative units are preserved in sampled channels
  for the realization boundary. Scale oscillation must remain positive and nondegenerate
  at both extrema under the spatial transform validity contract.
- Named `markers` are metadata with optional scalar payloads; compiled integer
  payloads retain their signed 64-bit type and floating payloads retain double precision. Pose evaluation
  never dispatches signals.

Defaults are once playback, replace blend, rate 1, gameplay clock, local oscillation
space, zero phase offset, and linear easing. The domain rejects invalid time, rate,
complexity, conflicting writers, invalid local node paths, and degenerate transform
samples. Additive opacity is an offset clamped after addition to the preceding layer;
numeric material channels add componentwise. Pivot and visibility are replace-only.

## Implementation scope

#678 establishes deterministic sampling and the authoring/compiler/package boundary.
Live clock selection, node attachment realization, viewport-relative motion conversion,
Scene cues and timeline UI belong to subsequent Phase 2 tickets. Legacy Character
idle oscillation remains active until the live realization cutover in #679.
