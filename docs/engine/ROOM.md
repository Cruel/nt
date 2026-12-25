# Room Component

## Contract

A `RoomDefinition` is immutable compiled gameplay content. It owns its Stage mounts, owner-local
Features, semantic spatial claims, Reachability, description, lifecycle programs, Script Hook
mappings and Exits. Visual geometry, cameras, cast and input regions belong to mounted Stages,
including Room-owned Inline Stages. Rooms can declare owner-local typed Properties and compatible
Traits; neither merges spatial or behavior declarations.

A declared Room authoring record may attach one same-kind Archetype. The editor resolves the complete
single-base Archetype chain for editing and preview, stores instance edits as explicit overrides, and
materializes the effective Room configuration when the Archetype is detached. The compiler emits only
the flattened `RoomDefinition`; Archetypes never become runtime Room identities or mutable state.

`SessionState` owns mutable Room state: the active and previous Room, visit counts, presentation
state, and sparse Property overrides addressed by exact Room identity plus Property key. Categories,
tags, selections, graph coordinates, and preview state are editor-only metadata.

## Shared Stage presence and Reachability

A continuous Stage is a shared spatial presentation, not a shared Room identity. Mounts on
participating Rooms may declare `slotClaims`: each claim contains a public Stage Node `node`
path, an owner-local `placementId`, and an optional `group`. This link uses the
Stage Node for the entity's authored visual bounds and spatial anchor; the Room owns only
the semantic slot identity and occupants. Different Rooms cannot claim the same node on one continuous Stage. The Stage's
mounted occurrence persists when navigation changes the Current Room; visible Interactables
from sibling Rooms with claimed placements remain present. A Stage may also declare `cast`
entries with `id`, `node`, `character`, `condition`, and optional `visible`. These use the
Character's default appearance unless a Stage cast selector overrides it. Rooms have no cast field;
Character Location does not control these appearances.

The Current Room's optional `reachability` rules have exactly one match (`subject`,
`slotGroup`, or `room`) and a `mode`: `full`, `visual-only`, or `distant`. A distant rule must
specify either a nonempty `verbs` allowlist or `approachExit`, the ID of an Exit owned by the
Current Room. Exact subjects (including owner-qualified Features) outrank slot groups, which
outrank sibling Room rules. Within a specificity tier, the first applicable declaration wins.
Current-Room presence defaults to full; shared sibling presence defaults to visual-only.
Visual-only regions do not intercept Canvas input, but visible opaque 3D geometry still
occludes. Reachability applies to Verb Offers and all bindings of player-submitted commands;
explicit script and Scene commands use their own authority. Approaching an Exit performs
ordinary guarded navigation, not a teleport or a Verb invocation.

## Navigation and lifecycle

The current Room-transition path is `FlowExecutor`. It validates the source/target and executes the
ordered `beforeLeave`, `beforeEnter`, `afterLeave`, and `afterEnter` Gameplay Command programs before
the corresponding Script Hook Registry handler. Before-leave and before-enter are pre-commit and
therefore admit only immediate non-yielding commands, recursively through both `if` branches.
Project validation rejects `call-scene`, `call-dialogue`, `notify`, and `run-lua` in those programs,
including effective Room Archetype configurations. `run-lua` is always Flow-capable: even
`error('intentional')` or non-yielding source is not eligible. Use an immediate `before-enter` or
`before-leave` Script Hook for Lua pre-commit work; Feature Lab's `diagnostics-pre` is a checked
intentional-failure example. After-leave and after-enter are post-commit and
may suspend on the normal Flow-capable command vocabulary, including child Scene or Dialogue calls.
The Room switch, visit increment, and view publication occur at the defined commit point. Failed
pre-commit work resumes the source; post-commit fault handling preserves the target. A suspended
post-commit program retains its exact lifecycle stage, flattened command cursor, and command-result
bindings across save/restore.

Expected navigation rejection is a finalized control-flow path, not a transition fault. Source
`onLeaveRejected` handles a rejected source `canLeave`; an Exit `onRejected` program takes precedence
for a rejected selected-exit condition, falling back to source `onLeaveRejected` when the Exit has no
program; target `onEnterRejected` handles a rejected target `canEnter`. The source Room visit remains
authoritative before any rejection command runs. Rejection programs are Flow-capable and may call a
Scene or Dialogue; after the declarative program completes, the matching `reject-leave` or
`reject-enter` Script Hook Registry handler runs as the deterministic extension point. Directed Room
Change remains authoritative: false exploration guards are diagnosed and ignored rather than routed
through rejection programs.

Every exit has a stable ID, a typed target Room, and a direction that is unique within its owning
Room, including `custom`. The built-in HUD presents one fixed control per direction; alternative
choices must therefore use distinct directions or another authored interaction surface. Lua, Map,
player, editor playback, and tests all lower navigation into the same typed input and lifecycle
transaction.

Room Features are stable semantic parts with IDs unique within their owning Room. A Feature may attach
compatible Traits and Properties and may appear as an exact Interaction subject through the
owner-qualified `(RoomId, FeatureId)` identity. Features are nested content, not a top-level
collection.

Stage Input Regions own geometry, priority, highlight and cursor; Room region bindings select
owner-local Features, exact admitted subjects or Exits. An inert `none` target is valid, omitted
from runtime semantic dispatch, and reported informationally. See
[Spatial Stage Contracts](../architecture/SPATIAL_STAGE_CONTRACTS.md) for spatial realization.

Animated navigation uses `RoomNavigationTransitionOperation`. It is deliberately
distinct from `SceneTransitionGroupOperation`, but both embed the same
`FinitePresentationOperationCommon`: operation ID, positive duration, skippability, gameplay clock,
easing, and exact source/target `PresentationSnapshotRevision` binding. The navigation target carries the
source Room when present and the target Room, and the request always carries an exact
`PresentationFlowCompletion`; animated Room navigation is therefore a `CausalBarrier`. The kinds are
`cut`, `fade`, `dissolve`, `material` (with a Transition Material), `camera-blend` and `camera-track`
(on one continuous Stage; the latter names a Motion Track). `cut` is immediate and allocates no
lifecycle; the others need a positive duration.

The live navigation executor prepares and publishes the complete destination presentation snapshot,
submits the exact operation through the engine-owned presentation bridge/coordinator, and suspends
Flow on the matching completion identity. Failure before the commit point restores the source;
cancellation or backend failure after commit preserves the committed target without fabricating a
successful completion.

## Placements and view

Canvas Stage Cameras own framing and reference size; their Nodes own the pose. Rooms select the
camera on each mount. Stage Nodes marked `anchor: true` expose stable Anchor identities for framing
or attachment. Captured Focus resolves an occurrence or Anchor once at operation acceptance.

Slot claims associate a stable Room-local placement ID with a Stage Node path and optional occupants.
On a Canvas Stage the claimed Node needs Canvas bounds. At its authored transform, their top left corner must be
inside the Camera's reference area, and they may not be larger than that area (`spatial.invalid_slot_geometry`). To
start a slot out of view, author it inside and move it with a track.
Node bounds and transform own geometry, and Nodes own painter order and Layout attachments. Exact
Interactable Instance Location, enabled and visible state remain in `SessionState`.

Runtime-created or dynamically moved Interactables may own at most one current dynamic occurrence in
addition to authored occurrences. Placement resolution uses the current dynamic slot or the authored
exact occurrence, then an ordered Drop Surface claim if a new placement is required. Explicit Stage
slot relocation is also supported. There is no generic fallback placement.
Ordinary Room moves sample a claimed surface when neither dynamic nor authored placement resolves. A missing
presentation path or rejected Drop rejects the move atomically. An explicit
advanced no-presentation policy is the only way to leave an Instance semantically in a Room without a
current occurrence. Dynamic occurrence identity and placement round-trip through SaveState.

The editor keeps three operations apart (`editor/src/renderer/project/room-placement-operations.ts`).
Removing an occurrence leaves the Instance's Location alone. Unplacing an Instance clears its Location
and all its occurrences. Destroying an Instance also removes its record, and is blocked while it
contains other Instances or another record uses it.

### Drop Surfaces

A Room claims Drop Surfaces on its mounted Stages in authored order. For example, for a mount
with slot ID `main` and a Stage Node named `table` under `furniture`, the Room data contains:

```yaml
dropSurfaces:
  - slotId: main
    node:
      compositionInstances: []
      terminal: [furniture, table]
```

On the Stage Node, a Canvas Drop Surface can use rectangular local bounds, an optional normalized
polygon or coverage Image Asset, and an independent luminance depth mask:

```yaml
dropSurface:
  kind: canvas-region
  bounds: { x: 0, y: 0, width: 400, height: 120 }
  mask: table-coverage
  depthMask:
    image: table-depth
    minScale: 0.6
    maxScale: 1.0
    painterOrder: [10, 30]
    zpos: [0, 20]
```

Omit the mask and polygon for a rectangular region. The optional depth mask interpolates the
resting scale and supplied order/depth ranges from black to white. An opaque region mask uses
luminance; a non-opaque region mask uses alpha. A World Stage may instead declare a
`world-plane` with local XY bounds and optional UV coverage mask, or `world-slots` with ordered
entries containing an `anchor` node address and optional local-plane `radius` in meters.
Stage records do not name their claiming Rooms. See
[Spatial Stage Contracts](../architecture/SPATIAL_STAGE_CONTRACTS.md#drop-surface-domain-contract-730)
for the sampling and persistence contract.

Stage cast entries present Characters independently of their semantic Location. Room resolution
derives the presentation from mounted Stages, semantic state and desired presentation overrides.
Node planes and painter order control Canvas compositing. Runtime-selected presentation remains
scoped desired state; derived geometry is not an independent gameplay identity or save authority.

## Authoring and validation

The Room record owns typed descriptions, conditions/effects, owner-local Features, exits and
optional transition overrides, lifecycle hooks, and an explicit stack of mounted Stages. Its spatial
claims refer to Stage-owned geometry, including slots, Drop Surfaces, and input regions. Room-owned
presentation is authored through Inline Stages; shared Stages retain their own record identity.
Validation
rejects stale references, duplicate identities, incompatible
Feature Trait/Property assignments, invalid slot and region binding ownership, invalid cast
selectors, transitions, and Script Hook module references/exports. The compiled
transition precedence contract is explicit request, selected exit override, then project default.

The Room editor uses the shared categorized-editor shell also used by Settings and Project Settings.
For invalid native working records, it projects valid Room fields independently rather than
substituting a default Room when one field fails schema validation. In particular, a localized
Description key may be empty or incomplete during editing without resetting the Room name
or other fields. This leniency is presentation-only: canonical Room validation and
runtime compilation still reject invalid keys and other malformed data.
Room categories expose general settings, Features, navigation, properties, and behavior. Spatial
editing uses the Stage editor and the shared native viewport authority, with Inline Stage ownership
qualified by Room and Inline Stage identity. Stage geometry and Room semantic claims are separate:
removing a slot occupant does not destroy the underlying Interactable Instance or rewrite its
semantic Location. Feature editing covers stable ID, label, compatible Traits, and compatible
Properties. The focused native engine preview realizes the mounted stack, including its layouts,
input regions, and runtime effects. There is no separate browser-native Room geometry editor.

## Editor preview

Focused Room preview prepares the Room's mounted Stage stack and reachable resources, including
cast, slot occupants, region bindings, Layouts and pure resolve hooks, without entering the Room
or executing its gameplay lifecycle. The native focused presenter owns the display and input
projection. A prepared candidate publishes atomically; failure or supersession preserves the
previous committed visual. Gameplay actions emitted by Layout Lua remain passive in focused
preview. See [Native viewport authority](../adr/0004-native-editor-viewport-authority.md).

The Room editor presents exit destinations through the shared searchable record selector filtered to
Rooms, so large projects can find targets by room name, ID, or tag without rendering every Room in a
field menu. Exit directions use a compact visual compass selector for the eight directional values
and the custom-direction value. The Exits heading lists each destination as a link that opens or
focuses that Room’s editor tab. The card has no separate heading row; its centered compass sits on
the left, the delete action is centered at the far right, and the remaining fields use inline labels
in the content column between them. Availability uses a condition-type dropdown and only reveals the
condition-specific Lua or variable controls when needed. When a destination Room has no exit back to
the source in the opposite direction, the exit card warns the author and can add that reciprocal exit
to the destination Room as an undoable manual-save edit. If a return exit already targets the source
but uses a different direction, the warning identifies the mismatch and can correct the existing
exit instead of adding a duplicate.

## Implementation and tests

- `CompiledProject`, `SessionState`, `FlowExecutor`, and `runtime::RuntimeSession` own final runtime
  loading, state, execution, and input/output behavior.
- `tests/core/flow_executor_tests.cpp` covers hook ordering, commit behavior, and failed transitions.
- `tests/script/typed_room_execution_tests.cpp` and
  `tests/script/typed_runtime_session_*_tests.cpp` cover Room views, navigation, and typed inputs.
- `tests/core/session_state_tests.cpp` covers Room state, placements, Trait-backed Property resolution,
  and owner-local overrides.
- `tests/core/save_state_tests.cpp` covers definition-derived Room-loop reconstruction, desired Camera
  View persistence without interpolation progress, scoped environment persistence,
  stale-owner/missing-resource rejection, and failure-atomic restore.
- `tests/core/presentation_coordinator_tests.cpp` covers typed Camera operation validation,
  replacement, skippability, and checkpoint classification.
- `tests/render/world_transition_tests.cpp` covers exact-revision Camera View interpolation and
  temporary Focus/Flash realization over unchanged desired framing.
- `tests/render/world_presentation_tests.cpp` covers typed environment realization and phase-zero
  backend restart.
