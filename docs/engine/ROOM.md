# Room Component

## Contract

A `RoomDefinition` is immutable compiled gameplay content. It owns its background, owner-local
Features, image-relative Hotspots, conditional world-overlay Layout mounts, declarative cast, props,
and reconstructible environment loops, an optional typed composition Script hook, description,
ordered declarative enter/leave effect programs, direct Script Hook mappings, exits, and generic
`RoomPlacement` anchors. Room is a Property-bearing identity and may declare an ordered set of
owner-local typed Properties directly on the Room authoring record. Those Properties belong to the
exact Room identity, carry their own type/nullability/enum contract plus concrete authored Value,
and do not require a project-wide identity Property declaration. The same Property key may therefore
mean something unrelated on another Room. Rooms may also attach compatible Traits; Trait-backed
Properties derive their typed schema directly from those Trait contracts and compile as exact-owner
Property declarations for the Room runtime identity
slice and do not merge Features, exits, placements, overlays, resources, or programs.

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
path, an owner-local `placementId`, and an optional `group`. This additive bridge uses the
Room placement for the entity's authored visual bounds and the Stage Node for its spatial
anchor. Different Rooms cannot claim the same node on one continuous Stage. The Stage's
mounted occurrence persists when navigation changes the Current Room; visible Interactables
from sibling Rooms with claimed placements remain present. A Stage may also declare `cast`
entries with `id`, `node`, `character`, `condition`, and optional `visible`. These use the
Character's default appearance; an overlapping Room cast declaration for the same Character
and claimed node replaces the Stage declaration, even when the Room condition is false.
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

Room Hotspots have stable IDs within their Room, normalized rectangular image bounds, a condition,
signed input priority, highlight policy, one target, and an optional cursor target. A cursor
target may select a system semantic cursor, a Project named cursor, or `none`; direct cursor images are
not part of the Hotspot contract. Unset uses the Project Hotspot default, which inherits the Project
Pointer default unless explicitly changed. A Room Hotspot may select `none`, an owner-local Feature,
another exact admitted subject, or one of the Room's exits. `none` preserves valid editor-visible
geometry but makes that Hotspot inert: it is omitted from runtime hit testing and semantic/navigation
dispatch. Validation reports this as informational rather than rejecting the content. Hotspots own no Verb or Interaction behavior. Exit
targets reuse the selected-exit navigation path above; subject targets reuse ordinary semantic subject
selection. Different Hotspots may intentionally select the same Feature and therefore produce the
same runtime subject identity.

The final animated request contract is `RoomNavigationTransitionOperation`. It is deliberately
distinct from `SceneTransitionGroupOperation`, but both embed the same
`FinitePresentationOperationCommon`: operation ID, positive duration, skippability, gameplay clock,
easing, and exact source/target `PresentationSnapshotRevision` binding. The navigation target carries the
source Room when present and the target Room, and the request always carries an exact
`PresentationFlowCompletion`; animated Room navigation is therefore a `CausalBarrier`. `Fade` and
`Dissolve` are finite kinds, while `Cut` is immediate and allocates no lifecycle.

The live navigation executor prepares and publishes the complete destination presentation snapshot,
submits the exact operation through the engine-owned presentation bridge/coordinator, and suspends
Flow on the matching completion identity. Failure before the commit point restores the source;
cancellation or backend failure after commit preserves the committed target without fabricating a
successful completion.

## Placements and view

Each Room also owns a logical `WorldPresentationSpace`. Its authored size defines camera coordinates,
its optional world-space bounds constrain framing, and its edge policy is either `contain` or
`overscan`. `contain` clamps the effective Camera View so rotated/zoomed framing remains inside the
authored bounds when possible; `overscan` allows the camera to reveal space outside them. The Room
owns one reconstructible default `CameraView { center, zoom, rotationDegrees }` plus zero or more
stable named Camera Views. These are presentation data only: changing camera coordinates never changes
Character or Interactable Location.

A Room may additionally own stable `RoomAnchor` regions. Anchors use normalized Room-space bounds and
exist only as reusable presentation targets. Captured Focus resolves an occurrence or Anchor once at
operation acceptance and stores those captured world bounds in the finite operation; it does not track
the source live while the effect is running.

A `RoomPlacement` is an occupant-free anchor with stable nested identity, normalized bounds, and
presentation metadata. Placement geometry has no stacking order. Character and Interactable
presentation occurrences may reference the same valid anchor, while each authored presentation
occurrence owns its own order. A placement may also attach one Layout; that attachment owns a separate
`layoutOrder` in `WorldOverlay` rather than borrowing order from the placement. The attached Layout is
spatially realized at the placement's projected bounds and follows the same active Room Camera
translation, zoom, and rotation as world content. Interactable semantic
Location, enabled state, and visible state remain in `SessionState`; a Room occurrence is a separate
presentation identity that references one exact Interactable Instance. One Instance may therefore
have zero, one, or multiple authored occurrences without duplicating the gameplay object.

Runtime-created or dynamically moved Interactables may own at most one current dynamic occurrence in
addition to authored occurrences. Each Room may also select zero or one generic fallback Interactable
placement. Placement resolution is deterministic: dynamic occurrence, authored exact occurrence,
fallback placement, then none, for Rooms without Drop Surface claims. Ordinary Room moves into a
Room with claims instead sample a claimed surface before committing semantic Location. A missing
presentation path or rejected Drop rejects the move atomically. An explicit
advanced no-presentation policy is the only way to leave an Instance semantically in a Room without a
current occurrence. Dynamic occurrence identity and placement round-trip through SaveState.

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

Character and declarative Room-cast occupants are resolved through the same Room-presentation
resolver, but Interactable occurrence identity remains distinct from semantic Instance identity.

Room-authored world presentation uses one total authored order per Presentation Plane, not one tier per
object family. Cast/Character occurrences, Props, and authored Interactable occurrences all occupy
`WorldContent` and may interleave there by their signed integer `order`. Environment occurrences use
their admitted `WorldBackground`, `WorldContent`, or `WorldOverlay` plane and participate in the same
order namespace for that plane. Room overlay Layouts and placement-attached Layouts share the
`WorldOverlay` order namespace. The Room's primary background remains the structural floor of
`WorldBackground`; it is not an authored occurrence slot. Internal sublayers of a single actor or
other occurrence remain contiguous within that occurrence and do not consume additional authored
slots. Authored order values must be unique within each Room/plane pair. The editor normally allocates
sparse values and only deterministically rebalances a plane when the requested move cannot fit between
existing values.

`RoomView` publishes visit count, resolved description text/markup, background, overlays, placement
bounds and labels, live Interactable state, and resolved exits. RmlUi and other presentation code
consume this value view only; they do not own navigation, flow, or saves.

Room environment records are immutable definition-derived desired presentation. Each record has a
stable nested `RoomEnvironmentId`, condition, optional image/Animation Visual, required material, normalized bounds,
world plane/order, clock domain, UV scroll rate, opacity, and visibility. Room resolution derives
these records after load; they are not duplicated in save bytes. Runtime-selected environment records
with explicit presentation owners use the scoped desired-state path and are persisted separately.
Authored Environments use only the canonical `visual` field; the Phase 1 temporary image `asset`
field is rejected by authoring, compiled-project, and focused-preview contracts. Animation backend-local
phase is not persisted.

## Authoring and validation

The current version-4 authoring schema uses strict Room records with typed descriptions,
conditions/effects, owner-local Features, semantic Hotspot targets, exits and optional transition
overrides, World Presentation Space, default/named Camera Views, Anchors, placements, cast, props,
an optional fallback Interactable placement, environment loops, overlays, composition hooks, and required `scriptHooks` storage for zero or more
direct lifecycle handler mappings. The current compiled-project format atomically contains the resulting
Room shape: every producer emits World Presentation Space and Anchor fields, and both TypeScript and native
consumers require that same shape. The canonical default remains a
1920×1080 centered View with no Anchors. Validation
rejects duplicate nested IDs, duplicate authored presentation orders within a Presentation Plane,
stale Room/Character/Interactable/Feature/Layout/resource/Script
references, incompatible Feature Trait/Property assignments, invalid owner-local Feature or Exit
Hotspot targets, invalid placement ownership, invalid pose/expression/idle combinations, invalid
environment resources/opacity/planes, invalid transitions, bounds, direct Script Hook module references/exports, and hook data. The compiled
transition precedence contract is explicit request, selected exit override, then project default.
Live realization uses the final revision-bound Room-navigation operation contract described above.

The Room editor uses the shared categorized-editor shell also used by Settings and Project Settings.
For invalid native working records, it projects valid Room fields independently rather than
substituting a default Room when one field fails schema validation. In particular, a localized
Description key may be empty or incomplete during editing without resetting the Room name,
background, or other fields. This leniency is presentation-only: canonical Room validation and
runtime compilation still reject invalid keys and other malformed data.
General, Camera, Composition, Hotspots, Navigation, Contents, and Behavior categories keep only the
selected group mounted, retain the selected category as Room tab state, and route workbench targets
to their owning category before reveal. Camera edits the logical presentation-space size, optional
bounds, Contain/Overscan policy, default/named Views, and Anchors; focused Room preview consumes the
same values immediately. Composition contains the command-backed Interactable occurrence editor and
a separate fallback-placement selector. Creating/placing an Instance, adding/removing an occurrence,
moving an occurrence between Room placements, moving/unplacing the semantic Instance, and destroying
the Instance are distinct operations; removing an occurrence does not destroy the Instance.
Hotspots contains nested Feature authoring plus Hotspot semantic-property editing. In Room Edit,
existing Hotspots are projected through the background source-image mapping and appear as distinct
selectable overlays. They participate in Contents and right-click disambiguation while ordinary
overlap clicks retain placement-oriented selection precedence. Selecting a Hotspot opens its normal
semantic inspector (ID, label, condition, highlight, input order, cursor, and target) without Room-space
move/resize handles. `Edit geometry` from that inspector, or the general `Edit Hotspots` action, opens the shared Hotspot
Focus workspace as a full-tab overlay while the normal Room editor remains mounted underneath and
inert. That workspace is geometry-only: authors can select, repeatedly draw rectangles, move, resize,
delete, pan, zoom, Fit, and use native 100% view. It keeps a local geometry undo/redo history and
independent owner/source navigation state. Hotspot Focus itself is animation-agnostic; a reusable Focus
transition shell owns the presentation around it. Room entry fades a tab-background backdrop plus an
uncropped source-image clone over the current Room presentation, animates that clone to the measured
Focus image presentation, then fades the complete Hotspot Focus workspace in as one surface. On exit,
the shell first positions the clone underneath the Focus image at its current pan/zoom presentation,
fades the complete Focus workspace out, animates the clone back to the Room endpoint, and finally fades
the clone and backdrop away to reveal the still-mounted Room editor. The transition shell consumes
source/destination image presentations rather than Room-specific fit policy so the same flow can be
reused by other editor previews. The Room adapter preserves authored background fit/crop/stretch and
Camera rotation while reconstructing the full source image outside the Room frame when needed;
reduced-motion skips the staged animation. `Done` commits the complete
Hotspot geometry session as one project undo step and returns with the most recently selected/created
Hotspot selected when possible; `Cancel` discards it. New Room geometry starts with target `none`, so
authors can draw and refine geometry before assigning gameplay semantics back in the Room editor.
Feature editing covers stable ID, label, compatible Traits, and compatible Properties.
Room background `cover`,
`contain`, `stretch`, and `center` transforms use the same normalized image-coordinate policy consumed
by runtime projection. No editor-preview-only manipulation contract exists.

The Room visual pane has persistent `Edit` and `Preview` modes stored with the Room tab state. `Edit`
is a browser-native authoring surface: it submits the Room world composition through the workbench group's
shared authoring WebGL authority and keeps authoring overlays in React/DOM. Its canonical projection
applies the authored World Presentation Space and default Camera View, including `contain` clamping,
to the same background, placement, Environment, Prop, Interactable, and Character/cast geometry used
by both layers. Direct Edit renders the agreed base world-composition subset with runtime-equivalent
background fit, shared Presentation Plane/order stacking, occurrence visibility, Character layer
composition, Environment opacity/UV motion, engine-2d Material specialization, texture overrides,
Property parameter bindings, and standard facets. Material animation uses the shared workbench-group
authoring clock. Every Room placement is outlined even when it has no occupant; a placement-attached
Layout is represented by a labeled placeholder at that exact projected placement bounds and is
visually subdued when rendered occupants share the placement. That placeholder represents the same
spatial footprint used by native placement-attached Layout realization; Edit still does not instantiate
the RmlUi document itself. `Preview` remains the existing focused
native engine preview and the authority for realized RmlUi, runtime Hotspot highlight rendering,
postprocess, transitions, and other player-only effects.

## Editor preview

Derived Room preview is graph-backed and does not compile or load a complete project or runtime
package. The editor queries the current Room closure, including incoming Character and Interactable
placement relationships, and builds one strict `noveltea.room-preview` document plus an explicit
hash-verified resource manifest. The document carries deterministic preview query state, resolved
non-Lua text, deferred condition/text expressions, composition source, exact material metadata,
World Presentation Space, current Camera View, Anchors, mounted Layout definitions, Game HUD state,
and the native display environment.

The native `FocusedPreviewPresenter` prepares typed asset leases, an isolated Lua environment,
focused query capabilities, Layout realizations, RuntimeUI values, passive input, and a complete
`RuntimePresentationSnapshot`. Mounted authored Layouts receive their normal Mount Contract in the
Room preview. Room overlays use `RoomOverlayLayoutMountKey`; placement-attached Layouts use
`RoomPlacementLayoutMountKey`. Both are Room-owned `WorldOverlay` semantic Mounts with preview-local
`room` and `session` Layout State, and both preserve their authored order relative to the rest of the
plane. Placement-attached Layouts additionally receive the exact placement bounds plus Room Camera and
are positioned, sized, and rotated to that projected footprint. RuntimeUI retains that normalized
Room geometry as the Mount Contract authority and reprojects the document root whenever the owning
RmlUi context metrics change, including host resize, reference/environment replacement, and UI-scale
reconfiguration. Focused Room candidates stage their semantic geometry before publication; committing
the candidate environment runs that same retained-geometry refresh before the staged Layout becomes
the committed visible owner, so it cannot retain pixels from the previous preview environment. State
commits survive ordinary same-Mount preview rebuilds without becoming runtime save state.
Gameplay actions emitted by Layout Lua remain passive in focused preview. World, Layout, UI,
environment, and resource ownership commit as one focused-owner swap. A failed or superseded
candidate releases its temporary state and cannot disturb the prior same-root visual.
Room-to-Room and Room-to-Layout/Shader changes use the same pooled-host generation and freshness rules
as other focused previews.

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

## Implementation evidence

- `CompiledProject`, `SessionState`, `FlowExecutor`, and `runtime::RuntimeSession` own final runtime
  loading, state, execution, and input/output behavior.
- `tests/core/flow_executor_tests.cpp` covers hook ordering, commit behavior, and failed transitions.
- `tests/script/typed_room_execution_tests.cpp` and
  `tests/script/typed_runtime_session_tests.cpp` cover Room views, navigation, and typed inputs.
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

Legacy Room/Object/Map records, raw hook scripts, controller bridges, and runtime exporters are not
supported paths.
