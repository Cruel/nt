# Interactable Component

## Contract

`InteractableDefinition` is immutable reusable configuration. It does not identify a live object.
Every live world/inventory object is an exact Interactable Instance with its own stable
`InteractableInstanceId` and a reference to one `InteractableDefinition` identified by
`InteractableDefinitionId`.

Interactable is Property-bearing and may attach compatible Traits. Trait members remain ordinary
Properties; identity, presentation, Feature ownership, interaction structure, and location do not
merge through Traits.

A declared Interactable Definition authoring record may attach one same-kind Archetype. The
Archetype contributes immutable presentation/configuration, Trait attachments, and Property
schemas/Defaults. Mutable Location/enabled/visible state does not belong to the Definition. Editor edits
operate on the resolved effective configuration and become explicit overrides; compilation emits a
flattened `InteractableDefinition` plus separate declared Instance records.

Interactable Definitions are reusable Property schema sources rather than live Property owners. They
may declare ordered typed Property contracts with optional Defaults and may intentionally leave a
required contract without a Default for concrete Instances to satisfy. A Definition Default is more
specific than an inherited Archetype Default, which is more specific than a Trait Default.

Definitions also declare intrinsic quantity behavior. `stackable=false` fixes every live Instance at
quantity `1`. `stackable=true` permits a positive safe-integer quantity and may declare an optional
positive `stackLimit`; omitting the limit means the portable safe-integer ceiling. Stackable
Definitions may still own presentation, Input Regions, Traits, and Properties, but they may not own
identity-bearing Features or Inventories. Changing stackability or reducing a Stack limit never
silently rewrites authored Instances: incompatible quantities or identity-bearing children are kept
in the Project and reported as blocking authoring diagnostics until explicitly repaired.

An Interactable may own stable nested Features. Each Feature has an ID unique within the owning
Interactable, a label, compatible Trait attachments, and compatible Property assignments. An exact
Feature subject is always referenced as `(InteractableInstanceId, FeatureId)`; a bare Feature ID is not a
runtime identity.

Definition presentation may select an Engine2D Material through a shared Material Application. The application contains the Material selection plus sparse typed parameter sources and sparse author-owned texture sources. Parameters may use literals, compatible Interactable Property bindings, or supported scalar standard facets; renderer-owned inputs remain read-only. Changing the selected Material does not delete incompatible saved entries: they remain dormant until a compatible Material is selected again. Every concrete Instance inherits this application and may author a more-specific sparse specialization: an optional Material-selection replacement plus parameter and author-owned texture deltas. Instance names override matching Definition names; absent Instance entries continue to inherit the Definition application, and Reset removes only the Instance delta. Dormant incompatible Instance entries are retained across Material switching and can reactivate when their compatible Material is selected again.

Presentation selects a canonical image or raster Animation `visual`, or explicit null. Animation
selection may name a motion or use its resource default. Nullable Visual `playback` uses the default
gameplay-clock loop; explicit policy supports once/loop, rate, clock, and semantic initial marker.
Owner-scoped desired motion targets Definition or exact Instance, following Material-selection
precedence without adding playback state to `InteractableState`. See [Animation](ANIMATION.md).

### Input Regions

`presentation.inputRegions` lists the clickable areas (Hotspots) of the Visual, up to 128. An empty
list means the Interactable is not clickable. The former `presentation.hotspots` modes are rejected.

Each region has a stable ID unique in the Interactable, a condition, a target, an input priority, a
highlight policy and an optional cursor. Its geometry is:

- a `rect` shape with normalized bounds on the whole Visual canvas, optionally with Animation-motion
  tracks and a `polygon` inside it; or
- a `box` shape in 3D space for an Interactable that uses `presentation.mesh`.

A region may narrow its hit area with either `sampleVisualAlpha`, which follows the current frame's
alpha, or an explicit `alphaMask` Image, never both. An `indexed` mask needs a `maskIndex` and an
Image with Nearest sampling. `hitTolerance` widens the area in logical pixels. If alpha coverage is
missing, publication fails; there is no fallback to the rectangle.

Motion tracks are keyed by absolute motion time, interpolate with `hold` or `linear`, and may mark
intervals inactive. Motions without a track use the static bounds. Track motion IDs and times are
checked against the Interactable's Animation Visual; an image Visual cannot have tracks.

The target is the owning Interactable (`owner`, the default for new regions), one of its Features
(`owner-feature`), another exact subject (`subject`), or `none`. A `none` region stays visible in the
editor but does nothing in the game, and validation reports it as information. Regions never own a
Verb or Interaction program.

A cursor can be a system cursor, a Project named cursor or `none`. The order is: region cursor,
presentation cursor, Project Hotspot default, then the native pointer. Instances cannot override it.

An Interactable with regions needs a Visual or a mesh. A `mesh` (`box` or `plane`) is for 3D Stages
and cannot be combined with a Visual or Material Application. See
[Features and Hotspots](../architecture/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md) for masks,
highlights and pointer routing.

## Instance identity, Location, and state

Declared Instances live in the project-level `interactableInstances` registry. Each entry owns its
stable exact ID, Definition reference, optional editor label, authoritative Location, enabled/visible
state, positive quantity, Trait additions/removals, sparse inherited Property overrides, ordered
Instance-local typed Properties, and one sparse Material Application specialization. Multiple Instances
may reference the same Definition and remain independent identities. Effective Property Values resolve
by specificity: Instance-local/override Value, Definition Default, inherited Archetype Default, Trait
Default, the declaration's own default, then missing. Effective authored Material state resolves Instance selection and named deltas
over Definition selection and named deltas, then Material/preset defaults. Resetting an Instance
override reveals the lower layer instead of copying that lower Value into the Instance.

Room geometry belongs to nested `RoomPlacement`, not the Definition. A mutable `InteractableState`
stores exactly one authoritative Location—owner-qualified Inventory, Room, or Unplaced—plus enabled,
visible, and quantity state. Room Location names only the `RoomId`; visual placement is supplied
separately by Room Interactable occurrences, which reference the exact Instance. A Room may author
zero, one, or multiple exact occurrences for the same Instance without changing its semantic identity.
Runtime state may additionally hold at most one dynamic Room occurrence for an Instance. New
placements are admitted through claimed Stage slots or Drop Surfaces, not a generic fallback placement.

Without Drop Surface claims, presentation placement resolves in this order: the Instance's current
dynamic slot occurrence, authored exact occurrence, then no presentation.
An ordinary move to a Room resolves
the required presentation before committing either Location or dynamic occurrence, so failure leaves
both unchanged. The explicit advanced `None` presentation policy permits semantic Room presence with
no occurrence. Moving out of a Room clears the dynamic occurrence. Moving an Interactable never
rewrites its Definition or authored Room occurrences.

For a Room with ordered Drop Surface claims, ordinary resolved moves sample a claimed surface
instead. The explicit `roomPresentation: drop` Gameplay Command policy requires a claimed
surface. In Lua, `noveltea.interactables.drop(instanceId, roomId)` requests the same atomic
operation. Supply a third argument such as
`{ claimIndex = 0, target = { kind = "uv", u = 0.75, v = 0.5 } }` to validate a normalized
point rather than draw from session RNG. A World slot pool accepts
`{ kind = "slot", index = 0, offsetX = 0, offsetY = 0 }` as its target. Claim and slot indices
are zero-based; omitting the target samples the selected claim. The optional Gameplay Command
`drop` field uses the same shape. Drops require an admitted evaluated destination surface,
normally in the current mounted Room; an unavailable or rejected surface leaves Inventory,
Location, committed placement and RNG unchanged.

Placement transforms are evaluated from the committed logical Stage snapshot and Motion Track
clocks, not the renderer's latest frame. Unmasked surfaces can be sampled headlessly; masked
surfaces require the corresponding decoded CPU mask bytes from the host.

Successful drops store a self-contained Stage-root transform (normalized Stage mount identity,
position, rotation, scale, painter order and zpos) rather than parenting the Instance to the
surface. Save restore uses that transform directly; mask-only recompilation changes the Save
Contract. See [Room Drop Surfaces](ROOM.md#drop-surfaces) for authoring examples.

Quantity mutations preserve exact identity semantics. Create-with-quantity always creates the minimum
number of new limit-respecting identities and never coalesces an existing identity. Split keeps the
source identity and creates one new identity with copied semantic state. Merge requires the same
immutable origin Definition, Location, enabled/visible state, effective Traits, and effective Property
Values and dynamic Room occurrence; the receiver survives and the donor ends. A split in a Room
inherits the source's resolved presentation placement as the new Instance's dynamic occurrence; a
split in an Inventory remains in that same Inventory. Exact transfer preserves identity for a whole-stack
move and performs one split for a partial move. `Add Quantity` fills only compatible Instances that
remain in the Definition's default semantic state, then creates the minimum number of new default
Instances. Consume decrements quantity or ends the identity at zero. Aggregate mutations use stable
Instance-ID ordering, require one semantic compatibility class, and are atomic on ambiguity,
insufficient quantity, invalid Location, overflow, or Stack-limit failure. Pure aggregate observation
may sum across compatibility classes.

Runtime-created Interactable identities use the shared gameplay-instance allocator. Split and
quantity creation therefore consume from the same monotonic allocator as other runtime Interactable
creation; ended identities are never reused, and allocator position plus quantity are saved.

An Interactable may declare owner-local Inventories. Inventory membership is derived solely from Interactable Location, and each Inventory reference includes both its owner and owner-local `InventoryId`. Inventory ownership may also belong to the Project/session convention, Characters, or Features. Containment is acyclic, and moving an Inventory owner changes descendants' derived effective Room without rewriting their direct Inventory Locations.

Inventory presentation is generic and exact-identity based. The Project owns one canonical player Inventory (`inventory` / `Inventory` in authoring); Project Settings authors its starting contents by locating exact Interactable Instances there and may designate one reusable default Inventory Layout. `Present Inventory` accepts Player Inventory or any exact owner-qualified Inventory and resolves its Layout as explicit command Layout, then Project default, then the built-in compact fallback. Inventory membership remains direct and semantically unordered; RuntimeUI publishes direct exact Interactable members in stable Instance-ID order and does not flatten nested container contents. Each row carries the exact Instance and origin Definition identities, quantity/stackability, presentation, and enabled/visible state. Activating a row uses the same exact Interactable Primary Activate/Verb resolution used by Room objects; there is no aggregate Inventory subject.

There is no separate Item model. The Project has no `itemDefinitions` or `itemStacks` collections, and
the compiled Project decoder rejects those fields. Do not add Item Definition or Item Stack records,
creation flows, Lua names or save variants. Countable objects are stackable Interactables, and every
stack is an exact Interactable Instance.

## Authoring, compiled, and state disposition

- **Authoring Definition:** collection-specific Interactable record, Trait attachments, ordered typed
  Property schemas with optional Defaults, intrinsic stackability/optional Stack limit, owner-local
  Features for non-stackable definitions, immutable presentation including its Definition Material
  Application, and Input Regions with semantic targets.
- **Authoring Instance:** infrastructure-level `interactableInstances` registry entry with exact ID,
  Definition reference, optional editor label, Location/state/quantity, Trait deltas, Material
  specialization, `localProperties` (inherited Value overrides and Instance-only Properties) and
  `featureOverrides`. The editor labels these entries
  `Initial Stacks` for stackable Definitions.
- **Compiled:** immutable `InteractableDefinition` records plus separate
  `InteractableInstanceDeclaration` records. Room occurrences refer to exact Instance IDs.
- **Mutable:** exact-Instance `InteractableState` and Property overrides in `SessionState`; Save-policy
  values, logical state, and any dynamic Room occurrence enter `SaveState` under the same Instance
  identity.
- **Tooling only:** categories, tags, colors, sort keys, notes, selection, and preview state.

Interactions use a closed Character/Interactable/Feature subject union, matched with the
[Subject Selectors](VERB.md#subject-selectors). Feature subjects retain their owner-qualified identity. Lua can access declared Interactable Properties through the ordinary typed Property API and
Feature Properties through the owner-qualified Feature helpers; neither API mutates arbitrary JSON.

## Implementation

Native validation in `tools/project_authoring/interactable_inventory_semantics.cpp` checks Definition
stack rules, Inventory and Feature ownership, and region targets. Exact Instances live in
`project.yaml`; their quantity, Location, Inventory owner, Feature override and containment errors
point there. Changing the manifest or a Definition rechecks the affected Instances, and a native save
checks those errors before it writes either file.

The editor authoring schema uses the current `interactables` collection for Definitions and the
project-level `interactableInstances` registry for exact Instances. The editor supports Definition
creation, nested Feature editing, semantic Hotspot target editing, an Instance list in the
Interactable editor, and Room workflows that either create-and-place a new Instance or place an
existing Instance atomically. The Interactable editor and Room composition surface expose the same
compact exact-Instance Property editor; both mutate the registry entry rather than a Room occurrence
or placement. The creation wizard accepts Definition identity, an optional
same-kind Archetype, and an optional image Visual. Choosing an image also creates one region covering
the whole image with `sampleVisualAlpha` on; without an image there are no regions.
The Definition editor's Visual picker admits images and Animations, with a default/named motion selector.
Input Region geometry is edited through the same full-tab Hotspot Focus workflow used
by Rooms. The normal Interactable editor retains semantic fields, while Focus owns only source-image
geometry, local undo/redo, Fit/native zoom, and transactional Done/Cancel behavior. For Animation
Visuals, Focus also exposes the Animation's motion selector and canonical absolute-time playhead with
play/pause, scrub, sprite-frame stepping, implicit/authored marker jumps, hold/linear key creation,
and inactive keys. Dragging/resizing while a motion is selected keys geometry at the current playhead;
motions without tracks display the static fallback bounds. Rectangle mode
stays active for batch creation and new rectangles default to the owning Interactable. Animation geometry inspection samples the selected motion frame at the Focus
playhead against the Animation logical canvas; the
focused Room preview stages and plays the full Animation through production resource realization.
A visible Room occurrence
whose Interactable has no Visual is allowed but produces an authoring warning because it will not render. `CompiledProject` decodes immutable Definitions and separate declared
Instances; `SessionState` initializes one live state per Instance, and typed mutations reject missing
Rooms/Inventories and containment cycles atomically. Authored concrete Instances with unresolved
required Property contracts are compile errors, and runtime Instance creation validates the same
effective contracts before publishing a new identity.
Placements have no occupant back-reference or Interactable owner. Lua, player, Map, and Interaction
operations all use these same typed Location and semantic-subject APIs.

Lua quantity operations live on `noveltea.interactables`, alongside exact Location operations. The
surface queries exact quantity and exposes create-with-quantity, split, merge, exact transfer,
Add Quantity, consume, and aggregate Definition quantity/transfer/consume helpers. These APIs return and
accept `InteractableInstanceId` identities.

At runtime, occurrences share immutable source textures and alpha coverage, but retain independent
Room-qualified authored/dynamic occurrence identities and playback epochs. Reconciliation
preserves compatible occurrences rather than collapsing all placements of an Instance into one draw.
Capture, highlight routing, and Trigger source bounds retain the selected occurrence while semantic
dispatch still carries only the exact Instance/Feature subject. Snapshots keep Visual selection and
logical canvas metadata unchanged as frames advance; hit testing and overlays consume the same
selected texture lease. Inventory rows show image Visuals as static icons and do not animate them.
