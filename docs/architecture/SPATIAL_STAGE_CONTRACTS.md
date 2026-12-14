# Backend-neutral spatial Stage contracts

The Stage foundation (#654) belongs to `noveltea_domain`. Its public interfaces are
`core/spatial_stage.hpp`, `core/spatial_math.hpp` and `core/feature_contract_graph.hpp`.
They do not depend on engine or graphics backend types. Room lowering, runtime state and
save integration, authoring/package integration, and renderer realization are subsequent
slices of #652. The intermediate cutover status is described below.

## Definitions and occurrence identity

Stages have one space (`Canvas2D` or `World3D`), an ordered node hierarchy, and ordered
outputs referencing Camera attachments. A Composition is a reusable node hierarchy, not
an independent output. Instancing a Composition nests its roots below the instance node.
Sibling node IDs are unique within their parent; IDs need not be globally unique.

The World3D lighting foundation (#796) adds a single optional Light per node,
including nodes expanded from Compositions. Canvas2D rejects Light attachments.
Light kinds are hemisphere, directional, point, and spot; colors are authored
in sRGB, converted to linear RGB for evaluation, and multiplied by intensity.
Direct light position and direction derive from the logical world transform
(local -Z forward), never from a camera-dependent billboard matrix. Hemisphere
sky and ground contributions sum within the mounted Stage only. Shadow budgets
are one directional and two spot lights; demoted lights remain eligible for the
eight-direct-light budget, ordered by shadow participation, directional priority,
and stable authored traversal order. The presentation backend publishes
`spatial.light_cap_exceeded` once per admitted Stage mount and snapshot revision.
Stage tone mapping defaults
to ACES; explicit tone mapping is only legal for World3D. The lighting result
is backend-neutral and does not itself implement GPU lighting or shadows.
The World3D Stage workbench exposes tone mapping and kind-specific Light
fields, including expandable shadow settings for directional and spot lights.
Mesh and Model shadow flags and Mesh Engine3D Material selection are authored
through the owning Stage or Composition save unit and support Undo/Redo.
Evaluated World draw primitives carry effective shadow participation separately
from authored attachment flags. Blend geometry never casts; unlit Model slots
neither cast nor receive; unlit opaque primitive Meshes may still cast. Explicit
casting on a blend-only Model produces a nonblocking admission diagnostic.
The Prepared Model unlit-slot metadata and effective Material overrides are
introduced by the Model material cutover (#800); Engine3D realization (#798)
consumes the per-primitive eligibility.

A Canvas group may opt into `flatten`, compositing its subtree through a color Render
Surface. Its optional grid mesh specifies nonzero column/row subdivisions (at most
65,536 addressable vertices), and its optional flatten Material applies to the composited
group, not its individual child Visuals. Both options require flatten; World3D groups
cannot flatten in Phase 1. The mounted snapshot retains the group contract and the shared
Feature Contract graph includes the group's Material and texture overrides, including
within nested Compositions.

- Authored identity is the Stage or Composition record ID and full node path in that record.
- Durable identity is the presentation owner, mount-slot ID, ordered full paths of
  Composition instance nodes, and terminal node path. Saved identity uses the existing
  `SavedPresentationOwner` mapping; Shell owners are excluded. For example, two instances
  of the same Composition have different instance path segments even when the terminal
  node is identical. Direct sibling nodes also have distinct terminal paths.
- `StageOccurrenceId` is a process-unique, monotonically allocated live handle, not a
  durable ID. Atomic recomposition retains an occurrence if its key, authored identity and
  parent occurrence remain the same. Removal/remount allocates a new handle. Borrowed
  node pointers are invalidated by successful recomposition. Restore remaps the owner,
  resolves the durable key against the new mount and reports/drops missing keys.

Standalone Stages default to `continuity: room-local`. Explicitly continuous
Stages in the live Room stack use `ContinuousStagePresentationOwner{StageId}`
and the canonical mount slot `continuous`; Room-local aliases and stack order do
not form part of that identity. A Room cannot mount the same continuous Stage
twice. Scene-owned mounts do not normalize to that owner. Continuous desired
state is retained only while the Stage is present in successive Room stacks;
unmounting clears that owner's desired state. The V1 save owner identifies the
Stage, not its Room alias, and requires a canonical slot and valid node address
on a continuous Stage mounted in the saved active Room.

Internal inline-Stage lowering reserves the synthetic identity
`room:<roomId>:<inlineId>`. The domain lowering function registers a
room-local definition and mount slot together, rejecting duplicate identities
or slots before publication. Its live mount uses the current Room visit as
owner, not the continuous Stage owner. Focused identity lookup checks the
owning Room's mount as well as the definition; a qualified identity cannot
fall back to a standalone Stage. Ordinary record-ID parsing still rejects
colons. This is an internal foundation for #735, not a second public Room
source shape; V1 source admission still accepts only standalone Stage
references. Private native focused preparation accepts an already-admitted
normalized inline Stage projection with its Room and local origin. It lowers
that projection through the same domain function during typed preview
decoding; the request identity must match the resulting Room-owned mount.
The origin participates in the source revision. It cannot be synthesized
from an ordinary standalone Stage source request. The V1 source session
does not produce this projection; #735 owns that admission change.

The standalone Stage editor exposes continuity and reverse Room usage,
alongside neutral named Input Region and Drop Surface declarations. Room
target bindings are not authored by these controls. World Input Boxes and
Drop Planes participate in native viewport authoring selection, framing, and
node transforms even without a rendered Mesh. In Select or Move mode, face
and edge handles resize the attachment in its evaluated local coordinate
system, keeping the opposite face fixed. Orbit the workspace camera to edit
an axis whose screen projection is degenerate. The native speculative overlay
retains the named Region or unique Drop Surface until the owning Stage command
is acknowledged; it never changes node TRS or sibling attachments. The same
local geometry is independently editable in the inspector. Authoring helpers
are not gameplay input targets and do not participate in static PNG rendering.

The desired sparse transform map is distinct from authored definitions, mounted snapshots,
and evaluated transforms. The Phase 2 domain transform order is authored base, desired
overrides, Motion Track replace samples, finite-operation samples, Motion Track additive
samples, disposable samples, and finally parent matrix composition. Replace layers affect
only explicitly present fields. Additive transforms add translation, multiply normalized
quaternions in base-then-delta order, and multiply scale components. Pivot is replace-only.
No per-frame operation sample or live handle is persisted by the foundation's save/restore
helpers.

The logical Stage evaluator accepts resolved Controller samples keyed by live occurrence.
Controller transform overrides replace the sampled local channels after additive motion and
before parent matrix composition. Controller visibility and Input Region admission affect
both Canvas and World logical outputs; the Reactive Driver realization uses that resulting
pose as its base but remains visual-only after CPU picking. These samples are not authored
definitions or durable desired state.

Controller attachments reference a certified Script Module. The native compiler derives
resource references from the closed literal call positions specified in ADR 0010, including
the cycle-safe static import closure, and stores them separately from the explicit
Controller dependency manifest. Primitive-only mesh creation also contributes the
`spatial-3d` feature. Both sets participate in package and readiness closure; only the
owning Controller's admitted roots and its resolved Composition resource inputs establish
its occurrence-local allowlist. Transitive readiness resources are not additional
Controller API authority. Controller-bearing Compositions cannot be transient spawn
targets. The authored attachment and its derived resource evidence participate in the
compiled Save Contract without adding fields to Controller-free Projects.

In the Stage and Composition editors, select an authored node in Edit mode to add or
remove its Controller attachment, choose and open its Script Module, configure its clock,
fixed step, escape behavior and transient-node cap, and manage the seven explicit
dependency families. The Activity Contract editor is available only for a Stage-owned
node when that Stage has no other primary Activity Controller. Input and payload type
domains are edited from their declarations; cancellation and cancel-activity escape
behavior are coordinated in one node-owned command. Changes target the exact authored
attachment, not a private expanded Composition occurrence.

The pure Motion Track evaluator in `core/motion_track.hpp` accepts absolute integer
milliseconds (`evaluate_motion_track`) or continuous floating-point milliseconds
(`evaluate_motion_track_at`) and produces typed channels without touching clocks, gameplay state,
or marker dispatch. Segments are scheduled relative to their parent; a completed channel holds its
last value until a subsequent segment writes it. Adjacent segments may share an endpoint;
the later segment owns that instant. Keyframes inside one segment must have strictly
increasing timestamps, and overlapping channel writers are rejected. Named inline tracks
are independent definitions; active-binding arbitration belongs to realization. Target-list stagger repeats one
leaf; child-group stagger offsets children in authored order. Internal visibility steps are
left-continuous; the terminal sample is exact. Numeric easing preserves the pinned Twink
equations, including corrected quintic-out, quintic-in-out and circular-in curves; authored
keyframe endpoints are sampled exactly. The easing reference samples are frozen independently
of the implementation. ADR 0005 and
[the module boundary policy](MODULE_BOUNDARY_POLICY.md) approve only private pure Twink math and
evaluation in the domain for the subsequent migration. See
[migration parity contracts](certifications/TWINK_MIGRATION_BASELINE.md) for canonical time,
baseline fixtures and the downstream gates.

The internal Lua ergonomics probe (#660) is compiled only into the script/runtime
test executable. Its disposable adapter augments a copy of the mounted Stage for
evaluation, owns transient child handles and Lua callback references, and discards
them when the parent occurrence disappears or the test host replaces or rolls back
its frame. The test host supplies the actual runtime clock deltas and structured
picker results. It never passes the augmented graph into SessionState or save
encoding. Permanent edits use the native deferred RuntimeCommandGateway command;
execution rechecks the live occurrence against its durable address before updating
desired state. This is not a public StageController, authoring API, or shipped Lua
binding. Run the focused cases with
`ctest --test-dir build/linux-debug --output-on-failure -R "Lua Stage probe"`.

## Spatial conventions

Transforms use column-major matrices and column vectors. Authored Euler angles are in
degrees and use `Ry * Rx * Rz`; evaluation uses normalized quaternions and shortest-path
SLERP. A local matrix is `T(position) * R * S * T(-pivot)`; world is `parent * local`.
Non-finite and degenerate transforms fail; invertible negative scale is supported.

Canvas coordinates are Y-down, and Canvas draws sort stably by presentation plane and
integer painter order. With reference distance `d > 0`, parallax factor is `d/(d+zpos)`;
the denominator must be positive. Camera pan is scaled by this factor. `zzoom=true`
compensates the depth-dependent scale, and `false` applies it. Forward Canvas projection
and inverse picking use the same view matrix. World coordinates are right-handed, Y-up,
in meters. Opaque geometry is submitted before transparent/billboard geometry (which
sorts far-to-near with stable ties); the graphics backend owns depth testing.

A Camera's pose is derived from its owning node's world matrix. Scale and shear are not
camera projection parameters; the basis is orthonormalized. 3D Cameras look along local
-Z and provide canonical clip depth [-1, 1], with viewport coordinates Y-down.
Perspective and orthographic rays honor near/far planes; billboard evaluation supports
Y-axis and full camera-facing orientation and retains the node's pivot. Canvas uses the
separate planar view matrix with reference size, zoom and parallax.
For a Canvas2D Camera, authored node `transform.position: [0, 0, 0]` centers the
reference canvas; XY position is a pan offset from that center, not an absolute point
measured from the canvas top-left. For example, on a 1920×1080 reference canvas, the
zero position frames (960, 540); setting XY to (960, 540) pans the view by that amount.
The bgfx submission boundary converts canonical clip depth to [0, 1] when the device
does not support homogeneous depth; the domain projection and picking remain unchanged.

Stage output order is bottom-to-top; Screen UI consumption and blocking input modes
take precedence. The topmost input-admitting viewport containing the pointer is selected,
even when it yields no node hit. Render-surface outputs do not directly admit screen
input. Hit results carry the live node and region IDs, local/world point, distance for
3D, and optional UV and normal. Alpha-masked regions require an available sample meeting
the threshold; opaque geometry can occlude a 3D hit without providing an input region.

The analytic Input Region model accepts a simple polygon of 3–128 vertices
in normalized rectangle UV coordinates (top-left origin), or an empty polygon for
the existing rectangle. Canvas and World planar analytic regions support a bounded tolerance of
0–64 reference pixels, defaulting to zero. Exact coverage wins before tolerance-only
coverage; tolerance measures distance to projected polygon or rectangle edges.
World fallback clips edges against the camera frustum and checks opaque depth at
both the pointer and the closest exact point. Volumes and Layout panels do not
support tolerance. Raster tolerance tests exact covered source cells inside the
logical-pixel search neighborhood, intersected with the analytic shape and crop.
Static, animated and retained video-alpha samples supply their source raster extent.
Retained Image masks and alpha coverage carry immutable conservative block
summaries built during asset preparation. Large source windows visit nearby
projected blocks first, skip empty blocks, and prune distant blocks only
after finding closer exact coverage. Mixed blocks still use original texels;
the index is neither a resampled mask nor a tolerance dilation. Its retained
memory is included in asset and prefetch accounting.
Animation-keyed polygon envelopes keep their authored UV coordinates when clipped
to the displayed source UV rectangle. Exact coverage and tolerance intersect
the original polygon with that crop, including disconnected concave portions;
neither stretches the surviving geometry to fill the visible rectangle.

Standalone Stage and Composition nodes may use the existing singular `inputRegion`
or a collection `inputRegions` (at most 128 uniquely named regions, not both).
The additive `polygon` and `normalized-rect` shapes use the node's planar bounds
or primitive Plane extents; `polygon` supplies normalized top-left UV vertices and
`normalized-rect` supplies a normalized `rect`. The existing `rect` shape retains
local coordinates. `hitTolerance` and `inputOrder` are optional. Named regions
without a semantic target, Composition Signal, or Layout panel remain inert.
The legacy Room and Interactable formats are unchanged.

Explicit masks use the existing Image reference `alphaMask` with an optional
`maskMode`: `alpha` (the existing alpha-only default), `alpha-or-luminance`
(alpha if any decoded source pixel is non-opaque; otherwise integer Rec.709 luma),
or `indexed`. Indexed masks require Nearest sampling, including localized variants,
and `maskIndex` in 1–255; the decoded red channel supplies the key, with zero red
or zero alpha reserved for background. On a node, one mask asset cannot assign the
same key to multiple regions. Missing decoded keys fail candidate preparation.
Explicit coverage is retained as a separately keyed immutable asset realization;
the Feature Contract includes it in package closure, prediction and mounted
residency. Ordinary visual textures do not acquire the extra CPU channels.

For aligned, planar regions, the optional `highlight` accepts
the existing `none`, `default`, and `material` HotspotOverlay forms (default
`none`). The highlight is independently keyed by Image Asset, mask mode,
threshold or index, and asset source generation; tolerance and occurrence are
not part of that identity. The binary Nearest R8 upload uses the same undilated
coverage predicate as picking. Candidate preparation retains the mask and
Material leases before publication. The owner texture remains sampler stage 0,
and the mask is bound at stage 1. On a World plane, the overlay is a blended,
depth-tested draw immediately following the owning geometry, without depth writes.
Custom overlay shaders must declare the mask sampler at stage 1. Unmasked
analytic regions bind the renderer-owned unit coverage texture at that stage
without adding an Image dependency or uploading an occurrence-specific mask.
Aligned sub-envelopes transform the exact coverage triangles into the owning
raster's UV coordinates. Analytic
polygons clip the overlay with exact triangulated geometry, independently of
mask resolution. Canvas direct reservations account for all triangles, and
World overlays use the same triangulation on depth-tested planes.
Visual-alpha highlights on Images and sprite-sequence Animations use binary
alpha-threshold masks derived from each source frame, including frames
selectable by finite motion operations. Candidate leases keep the masks
available; the displayed image path selects the exact corresponding mask.
Canvas video-backed visual-alpha highlights use occurrence-owned binary R8
threshold pages paired with the decoded WebP alpha ring. Equal byte cutoffs
share the same realization. Stage and finite-motion samples retain those pages
and their GPU residency charge; a retained alpha sample prevents overwriting
its matching threshold page. Video motions without prepared alpha coverage
fail closed. Highlights require an envelope aligned with the raster owner.
Animation-keyed envelopes
use the same active/inactive motion sample and UV crop as picking. The direct
Canvas reservation covers the maximum clipped triangle count for any sample.

Reusable Interactable definitions can declare `presentation.inputRegions` while
keeping the legacy `hotspots` variant at `none`. Each region has a stable ID,
condition, input order, target, cursor, highlight and normalized rectangular
`shape.bounds` envelope (including existing Animation motion tracks). Optional
polygon vertices are `{x, y}` coordinates normalized within that envelope.
The mask and tolerance fields have the same coverage semantics as Stage regions.
The synthetic Canvas Room Stage lowers each definition region separately for each
live instance; an owner-relative Feature target resolves to that exact instance
and Feature ID. A `none` target retains geometry but admits no input. Explicit
mask, visual-alpha and analytic highlights require an envelope aligned with
all or a portion of the raster, including Animation motion-keyed envelopes.
The bounded focused Room document carries the same region envelope, motion
tracks, polygon and mask/tolerance fields as passive editor geometry, including
regions with no target. This does not enable gameplay dispatch or hover-mask
realization in focused Room preview. The lowering does not introduce a
separate 3D Interactable placement model. The additive reusable
`presentation.mesh` form uses existing World3D Box/Plane primitives rather
than a Canvas Visual (the legacy Visual field is null and legacy Hotspots are
`none`). Regions use normalized rect/polygon envelopes on planes or local
`shape: {kind: box, minimum, maximum}` volumes in World3D units. The World
lowering converts top-left authored UVs to the plane's local XY coordinates
and resolves owner-local Feature targets against the exact supplied Instance;
it does not admit input without the caller's resolved eligibility. Placement
on mounted Stages is supplied by the subsequent #730/#731 projection work,
not by a second legacy Room placement schema.

Editor viewport selection is distinct from gameplay input: visible viewport outputs are
searched top-to-bottom until a visual is hit, including decorative/non-input-admitting
visuals. Selection is clipped to the visible viewport and excludes render-surface outputs.
World selection chooses the nearest intersecting visual; exact depth ties favor the later
draw, matching LEQUAL depth testing. Nested Composition visuals remain read-only selections.

World output evaluation derives the camera matrices, ordered draw geometry and Input
Region transforms from one evaluated mount. A primitive box is centered on the local
origin, with full extents from its size. A primitive plane lies in local XY at Z=0,
centered on the origin (size X/Y); rotate its node to place it on the ground. Visual
rectangles use their local bounds. The same camera-facing billboard matrix applies to
the node's draw geometry and regions. World rectangle UVs are top-left, with V increasing
downward. Only opaque draws contribute occlusion; transparent and billboard draws
are sorted back-to-front. Visible Region hits use descending input priority, then
distance and stable authored order. Missing alpha samples fail closed.

## Drop Surface domain contract (#730)

A Stage Node may declare one Drop Surface compatible with its Stage space.
Canvas regions describe local XY bounds with an optional normalized polygon or
coverage Image Asset. A separate luminance Image Asset can interpolate scale
and optional painter-order and zpos ranges. World planes use local XY and
top-left UV coordinates; World slot pools name ordered node addresses with
optional disk jitter. Rooms claim surfaces through an ordered list of mount
slots and node addresses; the Stage does not name its claiming Rooms.

The sampling seam accepts the evaluated Stage-root matrix, borrowed CPU mask
bytes and a copy of the session random state. A rejected candidate does not
consume the authoritative random stream. Explicit UV/slot targets consume no
random draws. A successful RuntimeWorld drop commits the semantic Room Location,
durable mount key, Stage-root position and rotation, resting scale, painter
order, zpos and updated RNG together. The resulting occurrence has no parent
relationship to the surface. Room-local keys use the durable Room owner;
continuous Stage keys use the normalized Stage owner and slot.

The current V1 save-state occurrence is discriminated by `kind`:
`stage-root` contains the committed placement, and `room-placement` describes
the still-supported authored Room-placement fallback pending #735. The old
undiscriminated wire shape is not admitted. Restore validates the mount and
finite transform without reading or sampling the mask.

The typed `RuntimeWorld::move_interactable` overload accepts explicit UV/slot
targets. Ordinary resolved Room moves use claimed surfaces when present;
`move-instance` with `roomPresentation: drop` and
`noveltea.interactables.drop(id, roomId)` require a claimed surface. An
optional `drop: { claimIndex, target }` on a Gameplay Command or third
argument to Lua `drop` selects a zero-based Room claim. Omit `target` to
sample that claim, or supply `{kind: "uv", u, v}` (normalized top-left
coordinates) or `{kind: "slot", index, offsetX, offsetY}` (zero-based
slot and local offset). The
production provider borrows the current admitted presentation's evaluated
matrices and resident CPU coverage/luminance. A stale or unavailable frame
rejects the drop. Committed occurrences project as independent Stage roots,
with no invented legacy Room placement ID. Native runnable compilation folds
the pinned source revisions of mask assets and their localized variants into
the Save Contract. Render-backend witnesses sample the retained masks and
evaluated surface/anchor matrices, realize the committed Canvas and World
placements, and verify that subsequent surface transforms do not move them.
Native public validation and runtime-package admission inspect pinned physical
mask images for valid raster dimensions and positive region coverage. A fully
black depth map is valid; unchanged resident mask revisions reuse the prior
inspection result.

## Shared Feature Contract graph

`FeatureContractGraph::compile` builds one typed dependency graph of Stage, Composition,
Asset, Animation, Material and Layout records. Resource-to-resource edges come from the
compiled content adapter; attachment edges are derived centrally. Missing reachable
dependencies and Composition cycles fail validation, including unused declared
Compositions. Expansion is bounded to 16 nested Composition instances, 128 node levels,
and 65,536 expanded nodes per Stage to prevent pathological recursion and expansion.
Each mounted Composition adds one to the instance depth, including repeated instances
of the same record on separate branches. The Stage root node is level one; both
ordinary child nodes and roots of mounted Compositions consume one level. Every
expanded node, including the mount node itself, counts toward the per-Stage node
budget. A reference to a Composition already on the active mount chain is a cycle.

Composition records may declare named, typed `inputs` (each with a required
`default`) and `signals` (maps from payload field names to input types). A mount's
local `inputs` map is sparse and overrides only public inputs. A node inside the
Composition can bind local fields through `bindings`, for example
`{ "transform.position": "offset", "inputs.tint": "accent" }`. The latter
forwards a parent input to a nested mount's declared input. Desired overrides take
precedence over authored mount values, which take precedence over defaults.
The occurrence registry's `prepare_with_composition_inputs` takes candidate-scoped
desired values keyed by public Stage mount node address. It rejects stale and private
targets and preserves committed occurrence identity; the Feature Contract graph
checks the resulting candidate snapshot before publication.
The `set-composition-inputs` Scene cue addresses a public mount by `owner`
(`invocation` for a staged Room or `active-room`), `target.slotId`, and
`target.address` (empty `compositionInstances`, non-empty `terminal`). It applies
`resetAll` first, removes the input names in `clear`, then inserts the values in
`set`. Clearing restores authored mount/default precedence, not a second override.
Conflicting set/clear names and unknown input names are rejected during compilation.
All enumerable cue operands participate in the declared Feature Contract closure;
runtime candidate readiness still uses the effective mounted values. The cue uses a
publication-admission transaction without a finite animation; rejection restores the
previous desired inputs and Flow position.
Private descendant paths are not writable through this contract. Signal emissions
name a declared signal and construct each payload field with either
`{ literal: value }` or `{ input: name }`.
Resource-valued inputs and signal literals use an explicit typed authoring reference,
for example `{ $ref: { collection: assets, id: portrait } }`, so that a string
input is never mistaken for a resource reference.

Text Styles belong to the root Typography registry rather than a record collection.
A `text-style` input declares a nonempty, unique `allowedStyles` array of existing
style IDs; its values use `{ kind: text-style, id: caption }` in authored and compiled
data. Defaults, mount values, cue operands and restored overrides must belong to that
domain. The declared graph includes every allowed style's transitive dependencies;
mounted readiness includes the effective value. The Save File V1 resource value uses
`{ kind: resource, type: text-style, id: caption }`. The `sc2:` projection treats
`allowedStyles` as a set, so reordering alone does not invalidate saves.

A `wait-composition-signal` Scene event selects a signal by `owner`, `signalId`,
and `target`: either `{kind: instance, slotId, address}` or
`{kind: composition, composition}`. The saved semantic wait retains this durable
selector, not the transient occurrence number. Emissions carry the actual mounted
instance and its live occurrence, and a stale occurrence cannot satisfy a wait.
Room Stage mounts may declare `signalBindings` entries containing `instance`
(a Stage node address), `signalId`, and `target` (`{kind: feature, id}` or
`{kind: exit, id}`). These bindings are local to that Room mount. A foreground
Scene wait has precedence; otherwise only Current Room Exploration dispatches
a matching binding through the existing interaction or navigation input path.
Finite marker crossings carry an operation ID and authored marker index. The
presentation bridge retains each delivery until the runtime consumes its exact
payload once. Queued crossings keep checkpoint promotion blocked even after
the operation's presentation-side barrier terminates; Skip consumes earlier
crossings before newly generated ones.

The same closure supports validation and package inclusion (all declared Stage and
Composition roots), mandatory readiness (mounted roots), speculative prefetch (predicted
Stage roots), runtime demand (explicit roots), and residency (current, candidate and
predecessor mount union). `required_features()` derives `spatial-3d` from the declared
closure, and `missing_compiled_features()` compares requirements with host support.
Ordinary 2D definitions require no optional feature. OS permissions use a separate
contract. Native validation and package export use the declared closure. Mandatory asset
readiness starts from the Stage occurrences in the candidate presentation. Structured
prefetch starts from the declared Stage IDs of predicted Rooms. Mounted Material applications
also supply explicit runtime demand roots for their Material and texture overrides. The mandatory
publication gate checks the authored Stage residency union against the exact candidate leases and,
when retained, the outgoing publication's leases before rotating the slots. Retained Stage frames
own their realized resource leases for their own lifetimes. Render realization stays at the host
boundary. The player and GameHost share the build's compiled feature list.
The renderer will advertise `spatial-3d` when it can realize authored World Stages.

## Legacy Room lowering (#655)

`RoomStageProjection` lowers the resolved visual records, rather than evaluating Room
conditions or invoking `compose` again. The default Canvas mount is owned by the Current
Room visit or Scene invocation, not by the Room definition alone. A programmatic ordered
list of Stage/slot pairs replaces the default Canvas; list order is the stacking order.

| Legacy family | Stage representation | Semantic or transitional metadata |
| --- | --- | --- |
| Room background | Root Node with color and/or raster/material Visuals | Background fit and material property owner |
| Camera | Camera Node, Canvas2D projection and viewport output | Existing camera view and edge policy |
| Character | Character or cast occurrence Node with one child Node per layer | Pose, expression, appearance, animation clips and speaking state |
| Interactable | Node keyed by resolved placement occurrence; optional Visual | Instance/Definition identity, enabled state and material scope |
| Prop | Node keyed by Room prop or scoped instance, Visual and bounds | Material/property owner and placement reference |
| Environment | Instance Node, Visual, tint, material and bounds | Scroll, clock and stop key |
| Room Overlay | Named marker Node with visibility and order | Screen Layout remains a separate mount; not a diegetic LayoutSurface |
| Room Anchor / placement | Named geometry Node with Canvas bounds | Authored Room reference |
| Rectangular Hotspot | InputRegion on its background or Interactable Node | Semantic target, cursor, highlight and label |
| Visual-alpha Hotspot | InputRegion sampling the owning Visual | Semantic target; animation/video alpha comes from the sampled Visual |
| Non-interactive Hotspot | InputRegion with admission disabled | No gameplay target is created |
| Scene stage policy | Inherited: retain underlying mount; staged Room: invocation-owned Canvas; blank: invocation-owned background Canvas | Legacy Scene layout and operation ownership |

Only a visible Current Room mount admits Exploration input. Hidden predecessor mounts
retain their occurrence identity while a foreground Scene replaces their output. Scene
Room visuals use the same authored node keys even when legacy actor/prop/environment
records require invocation-qualified identities. Runtime publication prepares a separate
occurrence registry and commits it only after legacy presentation acceptance.

Room resolution retains semantic metadata (including double-precision geometry,
material-wide and Interactable-Definition-wide overrides, Layout and Postprocess scopes,
sequencing and completion). The reverse Stage-to-family adapter was removed in #662;
mounted Stage Visuals and Sprite tracks supply rendering and motion resource demand.
Raster fit, crop UVs and camera clamping use common helpers in the Stage lowering;
authored hotspot edges are mapped into the visible source UV interval. Focused Room
preview supplies its bounded geometry and resource catalog to the same lowering.
The live Canvas and save cutover was implemented in #656, focused preview migration in
#659, and retirement of remaining legacy semantic structures is in progress in #662.
Detached Scene invocations retain
dormant Stage mounts while the foreground output stays visible; the mounts disappear
when the invocation completes or is cancelled. Changes to the Stage registry participate
in runtime publication independently of changes to the legacy snapshot.

The `sc2:` Save Contract persists Stage Node desired state by durable owner and node key.
Restore remaps owners and resolves keys
against mounted occurrences; missing nodes under mounted owners are dropped with a diagnostic
after successful runtime publication. Overrides under dormant owners are retained. The Stage
snapshot exposes the resolved desired state and changes to it advance the presentation revision.
V1 presentation state stores these records in `stageNodes` using the canonical 7-key row shape
(`owner`, `slot`, `address`, `transform`, `feature`, `motion`, `compositionInputs`),
requiring at least one payload field to be non-null and persisting desired ambient Motion Track
bindings without elapsed phase. Composition overrides are sparse, per public mount and durable
owner; `compositionInputs` is null or a non-empty map of declared input names to primitive,
vector, hexadecimal color, or typed resource values (`kind: resource`, `type`, `id`). Restore
validates the exact authored mount and its contract, including the admitted resource closure,
before reconstructing the desired state. Only currently mounted keys enter the candidate Stage
expansion; dormant owners retain their desired values.
An optional `light` field stores a non-empty sparse Light override independently
of `transform`. It supports `enabled`, `color`, `groundColor`, `intensity`, `range`,
`innerConeAngleDeg` and `outerConeAngleDeg`; saved colors are sRGB RGBA float arrays.
Absent fields inherit the authored or resolve-hook value. An empty gameplay patch
clears the override; the save field is then omitted. The `set-stage-light` Scene
cue uses the ordinary Stage owner, slot and node address with a `patch` object.
Gameplay patches merge with earlier durable patches and are admitted atomically;
Room and Stage resolve drafts instead change the derived Light before durable
overrides are applied. Light kind and shadow configuration are not patchable.
Composition color, number and boolean inputs may bind compatible private-node
`light.*` fields; these bindings affect the derived authored value of that
occurrence only. Motion Tracks then apply replace and additive Light channels
over the desired Light, followed by disposable Controller patches. Disposable
patches are excluded from saved state; Ambient Controller Light commands instead
merge into the same durable sparse override and participate in atomic batch
admission, Rollback and Replay.
An optional `modelPlayback` field is present only for a durable clip/override record retaining the entry identity sequence,
clip policy, phase (including the ping-pong return leg), resolved channel definitions and desired
Model Node overrides. It must be omitted when no such record exists, preserving model-free saves.
The native playback domain supports eight ordered sparse clip layers. Layer 0 retains
disjoint writers; higher layers admit one active writer each. Override layers interpolate
only written channels; additive layers use rest-relative deltas. Layer masks include
descendants of the selected Model Nodes. Save V1 records non-default layer settings,
nonzero entry layers, resolved morph channels, logical morph weights and node visibility
only when present. The scalar morph sampler accepts validated STEP, LINEAR and CUBICSPLINE
tracks independently of Ozz; the prepared morph payload is supplied by the asset pipeline.
Timed replacement retains one disposable outgoing blend per incoming writer.
Layer 0 may crossfade multiple displaced disjoint writers; higher layers retain one
outgoing source. Interruption samples the instantaneous composed sparse layer and
replaces the outgoing source with a snapshot, never a chain of old fades. The ramp
uses the incoming clip's clock, independent of its rate. Save/Restore, Rollback,
Semantic Skip and static preview sampling use the settled targets. Explicit gameplay
Input Region matrices are computed without the visual fade.
The ordered pose step interface can interleave layer sampling with semantic TRS and
morph overrides. Raw Models compose default morph weights, clip layers, authored and
durable logical weights, replacement/additive motion samples and disposable controller
samples in that order. The draw contract carries per-mesh target weights; prepared asset
decoding and vertex deformation are supplied by their respective pipeline tickets.
Model node visibility filters draw primitives by subtree without dropping the node's
evaluated transform or changing explicit tracked Input Region transforms.
Joint-tracked gameplay Input Regions always consume pose stages 1–4, including
on Activity-local and transient Models. Blocked joint ancestry is rejected.
Stage Node Controller transforms remain part of Stage Node picking.
Numeric Composition inputs may bind a local Model through
`model.morphWeight.<key>`; the logical key fans out to its selected physical
morph channels. Motion Tracks address the same keys using
`property: model-morph-weight` and `modelMorph: <key>`.
The Controller methods `morph_weight`, `set_morph_weight`, `node_visibility`
and `set_node_visibility` query or change the disposable Model sample; they do
not alter durable playback. The corresponding `commit_morph_weight` and
`commit_node_visibility` methods use the atomic Controller Model playback
command batch and are unavailable in read-only callbacks.
When a multi-mesh binding has unequal sampled weights, the scalar query returns
the first channel in canonical mesh/target order.
Committed finite Model Node Motion Tracks update only their targeted desired channels.
An override with mixed replacement and additive policies stores its disjoint additive
channels in the optional `additiveDelta` transform. Ordinary overrides retain the
original `transform` and `additive` representation; overlapping channels are invalid.
Inherited Scene and Dialogue invocation aliases resolve to the same physical Stage mount and
therefore share its durable Model writer set. Semantic Skip retains its policy across an untimed
Model admission cut; accepted finite `once` clips hold their terminal channels while loops keep
their existing phase.
Gameplay-clock bound Motion Tracks with Model Node channels instead publish their
elapsed phase with the admitted Stage snapshot. The optional `modelMotionPhase`
row payload records the binding identity, rate and integer microsecond elapsed
time; renderer and logical picking use that same phase. Ordinary non-Model
ambient tracks retain their phase-free binding contract. An unscaled bound
Motion Track cannot write to gameplay-tracked Model ancestry.
The strict V1 codec rejects retired 5-key rows, unknown keys,
all-null rows, and former family arrays.

In focused editor previews, clip audition is a disposable presentation sample, not
a runtime Model playback command or an authored record edit. The Model Asset
preview pins its glTF scene and clip ordinal to the inspected source revision.
Detached initial clip clocks are owned by the candidate realization and use
absolute elapsed time for fixed timeline samples. Viewport Model picking borrows
prepared geometry from the admitted frame, and Model Node drill-down identifies
the owning Stage occurrence and source-local node index. It is not an additional
gameplay hit region or a durable Model Binding. An ordinal is discarded when the
focused document revision changes; authoring must resolve a binding/name before
writing an override. Neutral previews leave Model clips and Model Motion Track
lanes unsampled; explicit scrub and Live modes evaluate the detached clocks.
Stage/Composition audition replaces initial clips only in the focused projection
of the selected occurrence and uses the same pinned selector/exclusion validation
as authored playback. The layered audition publishes a source-pinned replacement
clip list and an occurrence-scoped fade policy; the native presenter retains
previous live clip phases for that occurrence only. Initial authored clip lists
remain simultaneous, conflict-checked writers and have no fade duration.
Changing a layer's audition clip can apply a disposable fade; fixed timeline
samples settle directly to the replacement. A Model Node gizmo uses a final disposable TRS layer for
rendering and emits a sparse authored override through the CommandBus; additive
overrides stay in their additive basis. Explicit gameplay Input Regions never
consume that editor-only layer.

Canvas output evaluation uses the same camera/parallax and hierarchical transform matrices
for Sprite corners and Input Region picking, including source UVs for alpha sampling.
Input Regions compare their threshold against the retained source alpha sample. Images with
binary alpha use a bit per pixel. Images with partial alpha retain one byte per pixel.
Video picking samples the alpha page used by the current mask texture.
`StagePresentationBackend` realizes these outputs directly, sharing Sprite resource leases
and animation clocks across Camera outputs, retaining predecessor revisions, and admitting
all candidate viewport outputs together. The Stage snapshot travels with the presentation
revision through the runtime port and mandatory asset collection. The Renderer submits the
resulting affine quads in output order with per-output raster clipping and normal quad merging.
Private Canvas, World, Sprite and LayoutSurface realizers contribute only to the existing
candidate-owned frame and its pass plans. Sprite resource preparation, playback and Material
binding are shared across outputs; the per-tick decoder cache is scoped to the retained
revision traversal, not a camera. Only StagePresentationBackend can admit or publish the
candidate, retain or retire revisions, or select the committed input sample. See
[Stage realization ownership](../rendering/OVERVIEW.md#stage-realization-ownership).
The backend-neutral evaluator and FeatureContractGraph are unchanged by these realization seams.
The live Room renderer, pointer dispatch and Stage DevTools observations consume the Stage backend.
Focused Room and authored Stage previews use an isolated StagePresentationBackend.
The frozen Room adapter retains its resolved visibility acknowledgment while lowering
the presentation to Stage occurrences. Candidate resource and surface admission
precedes publication; a rejected candidate cannot replace the committed frame.
StageTransitionBackend samples retained revisions with gameplay
and unscaled clocks. Room and Scene transitions share a whole-stage target, while background,
Character, and motion requests map to Stage Node addresses. Sprite tracks carry the lowered
automatic and finite Character animation samples. Resolved material applications carry their
facet clocks. Resource preparation must succeed before Layout admission, and Layout edits are
admitted as a single candidate rather than a sequence of visible mount updates.

Canvas flatten groups own color-only Render Surface generations through the retained Stage
frame. Nested groups submit in dependency order and composite at their parent's painter position;
optional grids subdivide the compositing quad while retaining the same draw sampler. Group
allocations cover the output viewport, but submission uses the clipped subtree bounds, so finite
changes in those bounds do not require another allocation. Flatten materials sample the
premultiplied group image. Camera-to-surface outputs also own a generation and are producers,
not visible viewport outputs. Direct Canvas outputs need no additional surface.
Their admission instead validates the complete ordered quad set, including authored Material
programs and required sampler bindings, and reserves actual vertex/index storage from the
shared bgfx transient arena. The reservation includes retained transition endpoints and
conservative finite-operation/hover geometry. Alternative Sprite track and hotspot Material
bindings are checked without consuming additional geometry. Rejected or superseded candidates
do not consume draw slices; storage reserved during admission is reusable until the frame ends.
The geometry submission owner renews the committed demand immediately after the RenderHost submits each frame, before
other consumers can allocate from the next transient arena. Direct draws prepare their complete
sample (geometry and Material binding packets) before submitting any of its batches, including
native WorldOverlay and GameUi underlay batches. Compatible consecutive quads remain merged.
Admission retains an immutable CPU replay packet containing the complete ordered geometry,
resolved programs, uniforms, sampler bindings and resource leases. A successful render replaces
it with the latest complete sample. If new bindings fail, the retained packet is submitted using
fresh transient slices without resolving the failed Material again; picking uses the same retained
sample. Both transition endpoints prepare together before submission. Decoder color and alpha
pages referenced by a replay are protected against overwrite; the existing finite decoder rings
hold when full and resume when the replay is retired. No new Stage render surface or pass is
required. Reservations expire at the bgfx frame boundary; shutdown drops them.
World viewport outputs prepare an indexed mesh batch and a color/depth surface in the same
publication as Canvas outputs. The viewport compositor samples the completed World surface at
the output's declared stacking position. Render Surface outputs produce the same projected
image without adding a viewport composite. Input selection walks that same ordered output list
and ray-picks the topmost admitting World output. Stage frames pin the mesh texture leases
through admission, composition and predecessor retirement. Primitive Box and Plane meshes
share the Engine3D position, normal, tangent, UV and color vertex layout. A Mesh without a
Material retains the display-space raster texture and tint behavior of the unlit pipeline,
without tone mapping. A Mesh Material application requires the Engine3D role and owns its
alpha mode instead of the legacy transparent flag. Its resolved parameter and texture bindings
are sampled with the owning Stage. Each World output supplies only its Stage's evaluated
hemisphere and direct lights, tone mapping and camera position. Shadow-enabled directional
and spot lights use readable depth-only surfaces, produced before all camera consumers
and shared by cameras of the same mounted Stage sample. ReactiveDriver poses are evaluated
before light-space matrices and caster commands are constructed. Unused shadow sampler
slots bind a neutral white texture. Shadow targets referenced by queued camera draws stay
leased through frame submission; compatible idle depth targets can be reused in the next
frame, or evicted under surface-pool pressure. CPU admission failures retain the previous
camera image without promoting partially rendered candidates. Custom vertex-stage Engine3D
Materials on shadow-casting attachments are diagnosed by native validation and focused
preview preparation and excluded from the built-in depth pass. Visual Material
applications are still rejected in effective World3D space (including nested Compositions).
Space-independent Visual Material applications remain valid in Compositions used by Canvas
Stages. LayoutSurface Materials on World planes remain supported, independently of Engine3D
Mesh Materials. Separate World video alpha masks report an admission error. A World camera pose
transition samples the owning node in both
retained revisions. It interpolates translation, pivot and scale linearly and orientation by
quaternion SLERP, then reevaluates the projected geometry, billboard poses, transparent order
and ray-picking camera together. Both endpoints require the same parent pose and scale signs.
The typed playback input `BlendWorldCameraInput` names the mounted Camera Node and desired
transform. Runtime publication lowers it to `WorldCameraPoseOperation`, with the source
and destination revisions bound by the coordinator; rejected admission restores the desired state.
The first submitted sample uses the source pose on the candidate graph.
Candidate allocation or resize failure releases the candidate's generations without replacing
the previously retained frame. When a finite operation produces a snapshot, the host holds the
snapshot until the operation has been admitted. The backend prepares the Stage, validates the
producer graph and prepares the Layouts, operation and any whole-stage color targets. Lease
admission runs before the renderer retires old target generations and before the Stage, Layouts
and input ownership publish. The runtime retains the source state until that admission and
restores it if preparation fails. A rejected Exploration navigation returns control to the source
Room. The frame binds render passes after flushing presentation facts so its render plan and
framebuffer bindings use the same operation. A transition can reuse its previous target extent
if allocation at the resized extent fails.
The RenderHost reserves 24 pairs of Stage producer views ahead of the normal presentation views, including
on Web. Each admitted LayoutSurface document owns a stable, independent 20-view reservation
from 24 independent producer slots. The leased surface pool has 32 slots. Native video conversion
uses views 0–215; views 216–231 are reserved for pre-Stage shadow producers.
The reservation contains one scratch clear, eighteen private RmlUi views, and one final
replace-copy view. Private scratch storage is reused by the RenderHost independently of
the public leased surface pool. A slot cannot be reconfigured until its queued GPU frame
is submitted, even when the candidate is rejected or its document is unloaded.
The 1024-view bgfx configuration accommodates these nonoverlapping ranges; Canvas-only frames
do not allocate or submit LayoutSurface passes. Installed bgfx libraries must expose the
same 1,024-view capacity; initialization checks it before configuring presentation views.

The private bgfx Stage surface executor owns producer admission, queued generation leases
and complete-image promotion; the RenderHost owns the pool and pass declarations. The
geometry submission owner consumes the validated views, while the world composition owner
routes and composites the outputs. These boundaries do not change Stage publication or
retirement semantics. See [rendering overview](../rendering/OVERVIEW.md#spatial-presentation-foundation).

Finite Sprite material transitions resolve the legacy instruction selector to concrete mounted
node/attachment keys and interpolate uniform values between the retained endpoint revisions.
The source and target endpoint values must both match, so a more specific inherited override
is not inadvertently animated. Layout and Postprocess material sampling still need migration.

An authored LayoutSurface names its Layout and Render Surface on a World Stage Node with
one plane Mesh. The Mesh defines the panel geometry. An optional rectangular Input Region
limits the interactive area. A ray must intersect both the region and the plane to hit an
interactive panel. The hit reports the plane's normalized UV so that a region covering only
part of the panel still maps into the full Layout. Omitting the Input Region makes the panel
display only. Live realization admits a revision-local document with the Stage candidate and
allocates one pooled color surface per panel occurrence, shared across observing cameras. The
document is preflight-rendered before Stage admission into private scratch storage, using the
reference Layout extent and the existing RmlUi raster scaling. Hidden candidate documents
settle temporary CSS visibility without dispatching Show or Hide. The RmlUi frame submission
result must succeed before a replace copy is queued into the new public surface; any failure
rejects the candidate before publication. The already submitted image is reused by that
frame's World consumer. Subsequent incomplete panel submissions retain the last successful
image, including retained transition sources. Raster resize likewise admits new panel targets
before replacing their predecessors. An authored LayoutSurface engine-2d Material may
process the generation-checked premultiplied texture in panel UV space before the World mesh
projects it. The Material pass retains its own pooled target and asset leases.
Stage geometry and panel Material producers also submit into private scratch targets during
admission and live sampling. The complete dependency graph must fit the transient geometry
budget before submission. Public outputs are promoted in ordered view pairs only after all
critical submissions succeed; a failed live sample retains the last complete World output
and its associated ray-picking sample. Resident opaque surface-composite quads do not need
transient buffers, so the retained image can still be composed under arena pressure.
Arbitrary authored
World vertex programs remain outside this primitive path. Independent predecessor and candidate documents and surface leases
survive transitions and retire together. Panel contexts do not participate in screen-space input
or compositing. Admitted rays map UVs into the document's logical extent; capture is released on
ray exit, pointer_leave is delivered, and centralized cursor authority hides the host cursor until
the ray leaves or input is cancelled. Frame settlement reprojects the last stationary
host-logical pointer after Stage submission, including after a publication or resize.
Synthetic motion uses the same HostInputRouter admission as physical motion; effective
pause and blocking Screen Layouts suppress gameplay input. Other touch IDs cannot move
or release a captured panel's owning pointer.

Room hotspot highlights retain their material and mask leases with the Stage. Hotspot
bounds follow the owning Sprite's raster motion, and targeted transition picking uses the
last submitted Canvas sample. The same Stage occurrence and Input Region own hover, cursor
selection and pointer capture. Authored World LayoutSurface attachments use the same Stage
publication seam independently of the legacy Room overlay lowering.

Disposable transform samples do not enter saved state or semantic interaction messages.
A live admitted Region resolves to its stable gameplay target before dispatch; a typed
recorded navigation or interaction can replay without the original hit coordinates or
visual offset. Stale occurrence hits cannot resolve to a new mount. Existing finite
operations retain their checkpoint classification and causal barriers; any future stateful
visual driver affecting gameplay must explicitly provide reconstructible state or a
checkpoint boundary before it can affect gameplay.

### Reactive Drivers

An authored Stage Node may carry an ordered `reactiveDrivers` list of up to 64 filters.
Each entry selects a local `property` (`position`, `rotationDeg`, `scale`, `pivot`,
or `materialParameter`) and optional `clock` (`gameplay` by default, or `unscaled`).
Material targets additionally name one non-renderer-owned float `parameter` on the
node's Material Application. Authoring lowering publishes the driven custom uniform's
interface and supplies its resolved Material default as a literal occurrence binding
when there is no explicit override. Ambiguous targets and nonliteral overrides are
rejected. Transform filter values use local
units, degrees for rotation, and scale-factor offsets for scale; scalar filter values
use the uniform's units. Pointer parallax maps viewport X/Y to local X/Y (Z is zero)
or horizontal X to a scalar. A magnitude clamp bounds parallax and spring displacement.

The shared Stage and Composition inspector authors speech-reactive drivers on
the selected editable node, including the source, optional Character speaker,
envelope timing, gain, and transform or eligible float Material amplitude.
Driver edits use ordinary native record command history.

The backend evaluates filters against the pre-disposable sample; their visual offsets
compose in authored order. Nonfinite and negative gameplay/unscaled deltas are treated as
zero; positive finite deltas are clamped to 100 ms before conversion to checked Twink
nanoseconds (toward zero, less than one nanosecond lost per solver step). A sub-nanosecond
step does not advance a solver, including immediate parallax. Even the largest finite
delta is representable after clamping; a conversion failure clears the filter to neutral.

The domain privately uses `twink::math` for the three reactive solvers. Pointer parallax
clamps its desired offset before first-order `DampedValue` smoothing; authored zero smoothing
is immediate for a positive canonical delta. `smooth-damp` also uses `DampedValue` with a time
constant in seconds, not a half-life or velocity-aware `SmoothDamp`. It limits the proposed
movement radially to max speed times canonical delta before publishing the corrected state.
Both following filters solve relative to the current pre-driver target, then restore the
absolute filter value for the next sample. `spring` uses Twink's analytical `Spring` with
unit mass, authored stiffness and damping ratio, restoring the previous velocity; the legacy
critical approximation for ratios within 1e-6 of unity is retained. Radial displacement
clamping clears velocity, and no solver has a settling tolerance. The legacy neutral
spring fallback when damping ratio times natural frequency overflows is retained.
An underflowed millisecond-to-second time constant is treated as immediate, still subject
to the radial movement limit. Failed validated solver steps reset to exact neutral.
No heap storage, solver object or Twink type is retained in the public filter state.

The seed for value noise is a stable hash of the durable Stage Node key and the authored
driver index, not a transient occurrence ID. Its hash, lattice, amplitude and original
clamped double-second phase are unchanged; it does not use the shared solver clock.
Filter state is owned by the live renderer,
retired on unmount, and discarded on runtime-session replacement or a fixed-preview
replacement. Fixed timeline samples bypass driver evaluation entirely.

The renderer samples a separate visual copy of the neutral Stage output **after** finite
presentation effects. It never installs this copy as the admitted input sample: Canvas
Region geometry and raster-motion hit transforms, World ray cameras, occluders, and
LayoutSurface UVs all use the pre-driver output even when ancestors or Cameras are driven.
The complete draw plan retains the corresponding neutral input and exact resource leases.
Neither a driver declaration nor its state provides a gameplay mutation or signal API.

Authored Canvas Input Regions dispatch their compiled Feature or exit target from the picked
occurrence, including nested Composition children. Only the admitting Current Room can dispatch
Canvas gameplay targets. Scene-staged outputs can emit Composition Signals for Scene
waits but cannot dispatch Room Exploration targets. World Stage input and
LayoutSurface UV routing use the existing World output path. Spatial reference validation checks
the Asset kind and the qualified Feature or exit against compiled definitions for every declared
Stage and Composition.
