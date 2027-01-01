# Keep spatial queries and HUD Channels local to the live presentation

Status: accepted. Implemented in #1091 to #1104. Certification evidence and open gates are in #1105.
This records the design for [Stage Controller interaction](../runtime/plans/INTERACTIVE_GAMEPLAY_ROADMAP.md#2-spatial-controller-primitives-kinematic-collider-3d-input--two-way-controller--rmlui-channel) ([#1090](https://github.com/Cruel/nt/issues/1090)).

## A Controller can encounter geometry it cannot edit

A player rig must encounter walls owned by sibling Nodes. Restricting collision to its
subtree would force authors to parent the building to the player. Query enabled Colliders
across the caller's mounted Stage, filtered by collision layers. Even two mounts of the
same Stage have independent geometry.

A Node may have several named Colliders. A door can have a solid panel and a larger
proximity trigger. Within their subtree, Controllers read `node:collider_enabled(id)`
and `node:collider_layers(id)` and use `set_collider_enabled` and `set_collider_layers`
independently of visual visibility and opacity. Those overrides are disposable. Rebuild
a permanently open door from a Property or other committed state. Shape, role and tag
stay fixed. Controllers can transform Nodes or spawn Colliders with `ctx:spawn_collider`
or in transient Compositions under the existing limits.

Apply filters before testing transform compatibility. An unrelated tilted prop must
never stop the player. A Collider defaults to enabled, solid and layer mask 1. Use
integer masks from 0 to `0xFFFFFFFF`, require a nonzero authored mask, and match any
shared bit. An omitted query mask selects all bits and zero selects nothing. Rays default to
solids, overlaps to solids and triggers. Both accept explicit roles, including
containment. Movement and recovery always select solids and containment, never
triggers. Allow queries to exclude individual identities.

Every hit, including a movement contact, identifies the pair of live Node occurrence and
Collider ID. Intern the opaque `identity` userdata in a VM-local weak-value cache.
Fresh userdata with equal contents would break Lua table lookups. Return the same key
from `node:collider_identity(collider_id)` so a Controller can exclude its own shape
before the first query. An old key remains comparable after destruction but can never
identify a replacement. This lets Lua track entry and exit without engine contact
history. Return Collider ID, optional tag, layers, role and applicable point, normal
and distance. Return a Node handle only if the caller already has access to it.
Order overlaps deterministically and break equal-distance ray hits by stable Stage
and Collider order.

## Preserve analytic shapes under transforms

Canvas supports rectangles, circles, capsules and simple polygons, including rotation
about Z for movement. World supports boxes, spheres, capsules, cylinders and extruded
XZ polygons. Omit both local Y bounds for unbounded extrusion or supply both for a
finite span. Reject a lone bound or reversed bounds.
Only polygons can define containment. Accept concavity and reject self-intersections,
degenerate edges and zero area.

Allow tilted World solids and triggers in 3D rays and overlaps, including boxes,
capsules, cylinders and extruded polygons. Only containment polygons have a static
pitch and roll restriction. For movement or recovery, a selected box, capsule, cylinder
or prism must be upright in the evaluated frame. Reject a nonplanar participant with
`spatial.nonplanar_collider` before moving. Projecting a tilted solid onto XZ would
silently change its footprint. Use layers or a trigger role to exclude inspection
geometry from movement.

Check the effective basis including ancestors. Allow reflection, transform normals
accordingly and normalize winding. Rectangles and boxes allow independent orthogonal
axis scales. Circles, spheres and capsules require equal absolute scales on their
spatial axes. A cylinder requires equal absolute radial scales and allows an
independent axial scale. Polygons accept any invertible planar affine transform.
Shear within that plane is valid. Preserve the perpendicular extrusion axis in World.
Fail a query with `spatial.invalid_collider_transform` only for an enabled, selected,
non-excluded Collider whose transform cannot preserve its analytic shape. A conservative
radius approximation could close a passable doorway.

## Movement uses the boundary of the whole accessible area

Sweep a circle continuously on Canvas XY or World XZ. Keep World displacement horizontal
and preserve the origin's Y. Optional mover bounds `y_min` and `y_max` are offsets
from that Y. Reject reversed bounds and Canvas height options. Without bounds, test
the origin's elevation. Mere contact between the ends of two vertical spans does
not obstruct horizontal travel. Keep full three-dimensional rays and overlaps for
World inspection. Grounding, steps and slopes would require a separate movement policy.
Keep [avatar springs](0017-humanoid-characters-vrm-vrma-mtoon.md)
independent of Stage geometry.

Use the largest actual horizontal section of a sphere or upright capsule within the
mover's vertical span. An overhead obstruction may only graze the top of the mover.
For containment, include only polygons that admit the entire vertical span. If the
filters select containment but none admits that elevation, the start is invalid.
If the filters select no containment at all, only solids constrain movement.

Union matching containment areas **before** allowing for mover radius. Otherwise a
circle straddling two adjoining rooms fits in neither and catches at the doorway. Remove
internal seams, preserve disconnected components and keep holes that emerge when
corridors surround a courtyard. Merge partial shared edges without opening a passage
at a corner-only contact. Solids inside the union still obstruct movement.

Use double-precision intermediate geometry and deterministic seam handling. The
initial seam tolerances are 0.0001 m in World and 0.01 reference pixels on Canvas.
Contact separation is twice the seam tolerance. Accept resting contact within
tolerance without cumulative drift or pushing the mover past another boundary.
Limit polygons to 128 vertices and slides to eight per query, default four. Keep
the solver self-contained in `noveltea_domain`, without exceptions, RTTI or an
external geometry dependency.

Movement returns `position`, `travel`, `remainder`, ordered `contacts`, `blocked`
and `invalid_start`. It never moves a Node. An invalid start leaves the origin
unchanged. Automatically moving a player to the nearest legal point could take them
through a locked door. Let the author request `nearest_valid_position` with a required
finite positive `max_distance` of at most 1,000 m in World or 65,536 reference pixels
on Canvas. Keep elevation, filters, mover dimensions and contact separation identical
to movement. Return the original position if already clear, otherwise the nearest
valid position with deterministic coordinate tie-breaking. The result must be a valid
next start.

Even a short search can cover many overlapping obstacles. Bound candidate generation,
intersections and containment processing by deterministic work counts. A wall-clock
deadline could change the result across devices. On exhaustion return
`spatial.query_budget_exceeded`, distinct from finding no solution in range. Never
report a partial search as an exact answer. Set the work limit from implementation
benchmarks before V2 certification.

## Spatial reads see the Controller's own writes

Follow the existing Controller evaluation order. Read the logical pose after motion and
finite operations, earlier completed Controller work and the current callback's own
changes. Movement, spawning, destruction, admission and layer writes take effect on the
next query in that callback. Preserve parent-first evaluation and inner Controller
precedence. Cache geometry lazily and invalidate affected results when inputs change.
Exclude Reactive Drivers, visual deformation and disposable Model pose effects.

World position is the transformed pivot. The column-major world matrix retains the
complete affine transform for local and world point conversion. For `world_rotation()`,
return the unit quaternion from the same right-handed basis as `camera_world_pose`.
Normalize the world Z column, normalize world Y crossed with that Z to obtain X, then
take Z crossed with X for Y. Multiplying local rotations alone can disagree with the
view under reflected or non-uniformly scaled parents.

Share one `spatial_math` aim solver in `noveltea_domain` with
[ADR 0030](0030-stage-camera-selection-and-direct-transform-easing.md). Capture the
local rotation once, aiming local −Z from the transformed pivot at a world point or
accessible Node pivot with world +Y as the default up. Solve through the evaluated
parent transform and signed local scales. Verify against the same orthonormal basis
and reject singular, degenerate or unrepresentable aims atomically. Controller aim is
disposable. Scene aim follows the durable transform contract.

Keep the same pivot rule for Cameras. The Camera eye is the transformed local origin,
so rotating around a nonzero pivot can move the eye and leave the target off center.
Show an Editor advisory when aiming such a Camera. For exact framing, put the orbit
pivot on a parent rig and use a zero-pivot Camera as its child.

Use [ADR 0030](0030-stage-camera-selection-and-direct-transform-easing.md)'s output
namespace and first-authored-viewport default. Expose viewport bounds. Use fitted game
reference pixels for viewports and output-local dimensions for Render Surfaces.
Return **unclamped** pixels and viewport-relative `u`, `v` so prompts can slide off
an edge. The visible rectangle spans 0 to 1 from top left to bottom right. World
depth is signed forward distance. Test viewport bounds and near and far clipping
for `inside`. For either World projection a point behind the Camera returns its
signed depth, `in_front = false` and `inside = false`. Omit `x`, `y`, `u` and `v`
(Lua `nil`) so a prompt cannot appear flipped across the screen. Report the perspective
singularity at zero depth as a typed error. Support clipped World rays and optional
`zpos` and `zzoom` for forward and inverse Canvas projection. Report hidden and
unavailable outputs explicitly.

Keep Input Region picking separate from Collider rays. A painting can have a precise
clickable mask and a simple solid frame. A reticle pick uses current logical geometry,
including the caller's Camera transform and lens writes, with the latest admitted raster
resources. Follow the live blended view, occlusion, mask coverage, region priority,
overlay and input rules. An explicit selector cannot reach through a higher blocking
output. A pick needs no OS pointer, works under pointer lock and never dispatches a
click. Render Surfaces support projection only until input forwarding is defined.

## A HUD Channel carries live values and events

A reusable Layout declares `contract.hud`. Its Controller references the Layout once
through `hudLayout`. Validate literal references and known connections statically and
check dynamic names and values at runtime. Include the Layout and its transitive
dependencies in `FeatureContractGraph` for validation, packaging and readiness.
Use recursive State Shapes for values and event payloads. Admit
`any` only within HUD declarations and enforce bounded Persistable Values even there.
Existing scalar Layout inputs and signal fields, saved Layout state, Dialogue metadata
and Player Profile properties retain their current vocabulary. Sharing a value type
neither creates a Layout State Slot nor turns an event into a Layout Signal.

Each connected Layout Mount has one Controller. A Controller may supply several
Mounts of its declared Layout. Bind a mount-local `hud` root alongside `gameplay`
and `profile` inside the existing `noveltea` model. A global root would leak values
between copies of the same Layout. Expose `hud_connected` as a sibling root, outside
the authored namespace, and through `Game.mount_context():hud_connected()` during
Layout events. Keep System Layout Roles on their fixed contracts.

An ambient connection names a public Controller Node path and uses the mount selectors
from ADR 0030. Continuous mounts use `stageId`, other owners use `slotId`. Resolve Room
aliases to the same physical mount. Never reach into private Composition Controllers.
An ambient declaration alone does not mount a Layout. Save only the declarative
connection and `duringModalActivity` policy alongside the existing Layout Mount
configuration. Keep `sc2:` hashes unchanged for unaffected Projects. Resolve the
connection again after restore. While the target is absent, expose disconnected
status and contract defaults and reject events. Reconnect when an eligible matching
Controller returns. Never redirect pending events to the new occurrence.

Validate a patch atomically and discard pending writes on callback failure. Publish
one coherent snapshot before RmlUi updates, even without a gameplay publication. Hold
values on Controller pause and restore defaults on disconnection, fault or replacement.
Queue events until RmlUi returns. Recheck both occurrences and input authority before
delivery in order ahead of the next eligible Controller update. Discard stale events.
Never call back synchronously across Lua VMs.

Limit a contract to 64 fields and 64 events, with value depth at most 16. Allow
64 KiB of snapshot data and 64 pending events per Controller, with at most 8 KiB
per event payload. Use deterministic logical byte accounting across native and Web.
Reject oversized patches atomically and reject a new event on overflow with a
diagnostic. Coalesce field writes and dirty only changed fields. Keep events ordered.

## The Activity owns its overlay

Only the primary Controller's `hudLayout` mounts automatically on `run-stage-activity`.
Omitting the reference or setting `showHud: false` launches without an overlay. Repeating
the Layout ID in the Scene would allow the two declarations to drift. The Scene Editor
shows the inherited Layout and links to its editor.

Mount a gameplay-clock overlay at the front of GameUi above ambient gameplay Layouts
and display-only Session Stages. Prepare the Stage, Controller environments and hidden
overlay resources together. Run `on_mount` under Activity authority and flush valid
writes on success. Resolve immediate settlement or fault before showing anything.
Only an ongoing Activity settles the overlay geometry, dispatches `onshow` and publishes
the first visible frame. Failed overlay admission preserves the prior presentation.
Discard a faulted callback's writes and follow the Activity fault path. Tear down the
overlay on every exit, including faults, owner loss, reset, Load and Rollback.

The overlay spans the fitted game viewport, even for an inset Activity. This lets
authors draw a frame or controls outside the Stage rectangle. Position and clip them
in RCSS using the mount-local `activity_bounds` root beside `hud` and `hud_connected`
in `data-model="noveltea"`. Its `x`, `y`, `width` and `height` are normalized to
the game viewport from the top left, independent of UI scale.

| Layout Mount | Model `activity_bounds.available` | Model rectangle (x, y, width, height) | `Game.mount_context():activity_bounds()` |
|---|---|---|---|
| Inset Activity overlay | `true` | Activity bounds | Table with the four bounds fields |
| Full-screen Activity overlay | `true` | `0, 0, 1, 1` | Table with the full-screen bounds |
| Any other Mount, including a visible ambient HUD | `false` | `0, 0, 1, 1` | `nil` |

Temporarily hide ambient gameplay Layouts by default. An explicit
`duringModalActivity: visible` keeps an inset Activity's surrounding UI visible for
display only. Keep the Mount, document, local state and eligible HUD updates alive
in both cases without synthetic show, hide or remount events. Suppressed Layouts
cannot take focus, consume or block input, request pause, dismiss on Escape or
influence `CursorAuthority` through Lua or RCSS. A visible document alone is
insufficient evidence of cursor eligibility. Apply this to ambient screen Layouts
and gameplay overlays. Stage-attached Layout Surfaces keep their own policies.
Preserve Shell and DevTools priority. The Activity overlay uses normal input. Empty
space passes through to the Activity Stage only inside its viewport. The modal
boundary consumes unhandled clicks outside it. Set `EscapeDismissalPolicy::Ignore`
and stop the dismissal search before underlying Layouts so the Activity's
`escapeBehavior` governs. VN Hide UI cannot hide Activity controls.

The overlay has read-only gameplay access plus the HUD Channel. A UI-only Activity
can use a minimal Stage and the existing Controller clock. Adding another real-time Lua
loop to Layouts would duplicate scheduling and pause rules.

Preserve [Controller authority](0010-stage-controllers-and-activities.md). Only the
primary Controller may finish or cancel an Activity. Replay consumes accepted ambient
command batches and Activity settlements. HUD traffic, pointer deltas and analog
samples never enter Save data or Replay. Passive Save leaves live channels intact.
Load and Rollback rebuild them with fresh occurrences.

## Unlocking the mouse is separate from cancelling an Activity

Ordinary drag gestures keep pointer capture. Pointer lock is mutually exclusive with
capture. Intercept the first physical Escape before semantic mapping and consume its
repeats and release. Recovering the cursor must never discard a puzzle attempt.
A later Escape follows the ordinary input policy.
Gamepad East and Android Back retain their semantic behavior.

Expose `request_pointer_lock()`, `release_pointer_lock()` and `pointer_lock_state()`
on the Controller context. Report `pending`, `acquired`, `denied` and `released`
through `on_pointer_lock_changed(ctx, state, reason)`. Release on focus loss, fault
or loss of the owner and before blocking UI, Shell menus or interactive DevTools
take pointer input. Reacquisition needs a new explicit request. On Web an armed
request may use the next eligible user gesture only while the same owner remains
eligible. Honor browser denial and unlock notifications.

Acquisition clears hover and pointer-derived cursor state. Route mouse motion,
buttons and wheel exclusively to the lock owner, even over empty space. A stale
cursor parked over an inventory button must never activate it. Suspend absolute
RmlUi mouse interaction while retaining keyboard and gamepad admission rules.
`CursorAuthority` yields to the platform lock for its entire acquired lifetime.
On release immediately resume normal cursor arbitration and absolute pointer
routing without synthesizing a click.

Publish the following locked `PointerEvent` contract in
`engine/contracts/stage-controller-api.json` with the corresponding host and Lua
changes. Omitted fields read as `nil` in Lua.

| Field | Locked mouse event |
|---|---|
| `locked` | `true` |
| `primary`, `secondary`, `touch` | Existing button booleans, `touch = false` |
| `dx`, `dy` | Relative motion numbers on `on_pointer_move` only |
| `delta_x`, `delta_y` | Existing normalized scroll numbers on `on_wheel` only |
| `x`, `y`, `region`, `node` | Omitted. There is no absolute position or implicit hit |
| `local_position`, `world_position`, `uv`, `ray_distance`, `surface_normal` | Omitted on all locked events |

While acquired, `ctx.input:pointer()` returns `nil`. In locked callbacks,
`ctx:pointer_target()` returns `nil`. Use `pick_at` for a reticle hit and release
lock explicitly to interact with a clickable HUD.

Use the most recently meaningfully active connected gamepad, ignoring drift. Expose
signed normalized sticks with Y down and unsigned normalized triggers alongside
existing digital bindings. Support scalar deadzones and a rescaled radial stick
deadzone. Clear samples on focus loss, blocking UI, modal entry, gameplay-clock pause
and device removal. Require fresh admitted samples before resuming. Leave inversion
and sensitivity to Lua and defer remappable analog actions and multiplayer assignment.
