# Hotspot Authoring, Feature Semantics, and Runtime Input

This document is the permanent cross-cutting contract for Room/Interactable Features and image-relative
Hotspots. Entity-specific field descriptions remain in `docs/engine/ROOM.md`,
`docs/engine/INTERACTABLE.md`, and `docs/engine/INTERACTION.md`.

## Semantic model

A **Feature** is a stable semantic part owned by exactly one Room or Interactable. Features are nested
content, not a top-level collection. Their runtime identity is therefore always owner-qualified:

- Room Feature: `(RoomId, FeatureId)`;
- Interactable Feature: `(InteractableId, FeatureId)`.

A bare `FeatureId` is never a project-wide reference. A Feature may attach compatible Traits and
assign compatible identity-scoped Properties. Those values use the same Property resolver, runtime
override, save/load, Lua, validation, and diagnostics machinery as other Property-bearing identities.

Features are admitted Interaction subjects alongside Characters and exact live Interactable Instances.
Final Interaction commands bind those exact subjects to stable named Verb slots. Subject
Selectors may admit a family, required Trait, Interactable Definition, qualified identity pattern, exact
identity, or any supported subject; Hotspot identity itself never participates in slot matching.

A **Hotspot** is geometry plus pointer-selection metadata. It does not own a Verb, an Interaction
program, or an exact Interaction context. A Hotspot maps pointer geometry to one semantic target:

- explicit `none`, which retains authored geometry but creates no runtime interaction target;
- a Feature owned by the same Room or Interactable;
- another admitted exact Interaction subject;
- the owning Interactable itself; or
- for Room Hotspots, one owner-local Room Exit.

Different Hotspots may intentionally map to the same semantic subject. Once hit testing resolves a
Hotspot, downstream runtime input contains the semantic subject or Room Exit, not the Hotspot ID.
This is the identity invariant that keeps pointer selection equivalent to keyboard, Layout, Lua,
preview/debugger, and authored-test selection.

## Authoring and compilation

Room and Interactable records own `features`. Feature IDs are stable and unique only within their
owner. The editor exposes Feature authoring beside Hotspot authoring; Feature IDs remain stable after
creation so references do not silently drift. Deleting a referenced Feature is surfaced through the
normal dependency/validation diagnostics rather than by inventing a replacement identity.

Room geometry belongs to Stage Input Regions, including Room-owned Inline Stages. Room
`regionBindings` identify a neutral region by mounted Stage slot, qualified node address, and
region ID. They supply the Room-specific semantic target without changing the reusable Stage or
Composition. A binding must resolve to an existing neutral region and must be unique within the Room.
Interactable Visuals own their `presentation.inputRegions` directly. Both authoring surfaces support
explicit region geometry, sampled Visual alpha, masks, and hit tolerance. Interactable rectangles may add
motion-local tracks owned by that Hotspot. Each track names one Animation motion and contains
strictly increasing absolute-time keys with normalized bounds, an active flag, and outgoing
`hold`/`linear` interpolation. Before the first key and for motions without a track, static bounds
remain authoritative. Inactive sampled intervals publish no hit target at that geometry. The
Animation resource never owns these interaction tracks, so reuse and localization of Animation
content do not duplicate semantic interaction data. Regions have stable identities; their applicable
pointer-selection metadata belongs to the geometry owner. `none` is a valid explicit Room binding
or Interactable target. An unbound neutral region has no Room-specific semantic target. Validation
emits an informational diagnostic for an explicit inert target instead of rejecting it.

The dependency graph indexes nested Feature ownership, Feature Trait/Property dependencies, Hotspot
targets, and owner-local Room Exit targets. There are no exact-Hotspot Interaction-context edges and
no authored-test Hotspot-activation edges because Hotspot identity is not a gameplay subject.

The compiled-project boundary is `noveltea.compiled.project` format version 1. Compiled
Room/Interactable definitions contain nested Features, Interaction subjects include owner-qualified
Feature references, and Hotspots contain semantic targets instead of behavior activations.

Project-aware validation rejects duplicate Feature IDs, missing Feature owners, owner-local Feature
or Exit mismatches, incompatible Feature Trait/Property assignments, invalid target subjects,
unsupported image/mask combinations, incompatible highlight Materials, and invalid normalized bounds.

## Editor behavior

Standalone and Room-owned Inline Canvas Stage Visuals can open the shared Hotspot Focus workspace
from the Stage selection inspector. Inline ownership uses a qualified Stage identity
(`room:<room-id>:<inline-id>`) and the containing Room's Save Unit. Direct editing is limited to
authored owners; inherited archetype geometry is not an independent Room-owned Stage.
The Focus draft owns only the selected authored node's `inputRegion` or
`inputRegions`: rectangle and polygon editing, explicit Image masks (including indexed Nearest
masks), logical-pixel tolerance, and HotspotOverlay Material bindings. Existing single-region
storage is preserved; a new collection uses named regions. Local undo/redo does not edit the
Project; Done reconciles the draft with the latest admitted owner and creates one owning Save Unit
command. Cancel discards the draft. Mask source evidence is captured when a mask is first bound.

The optional native highlight preview projects the merged draft into a private focused Stage
snapshot and admits draft-only mask and Material dependencies via the semantic graph. Selecting a
region invokes the runtime's undilated highlight renderer without changing saved files or working
revision. For explicit raster masks and sampled Visual alpha, the image workspace displays the
covered texel cells clipped to the authored shape, with a separate rounded tolerance expansion in
neutral Visual logical pixels. Unmasked shapes retain a geometric tolerance guide.

Hotspot authoring separates geometry from semantics. The Room editor owns Region Bindings; the
Stage editor owns the selected Visual's regions. The Interactable editor owns its Visual regions
and semantic targets. `Edit geometry` opens **Hotspot Focus**, a reusable temporary full-tab workspace
over the owner's source image. The shared image stage provides selection, rectangle creation,
move, resize, region deletion, zoom, pan, Fit, native 100% view, and image-coordinate conversion.
Visual alpha is a region sampling option, not a separate authoring mode or geometry-less
Hotspot collection.

When the owner uses an Animation Visual, Hotspot Focus adds the common Animation timeline over that
logical canvas. Authors can select any motion, play/pause, scrub, step sprite frames, jump to implicit
or authored markers, and key the selected rectangle at the playhead. Geometry edits at a motion
playhead update the motion-local key rather than the static fallback; local undo/redo and the final
transactional Done/Cancel boundary remain unchanged.

Room Edit uses the mounted Stage view. Editing an Inline Stage's regions changes the authored
Stage node, not a parallel Room background geometry collection. Diagnostics for bindings route to
the Room's Region Bindings section, while diagnostics for Inline Stage content route to Stages.

Hotspot Focus keeps view state independently per owner/source target. Its native zoom basis makes
100% correspond to one source-image pixel per CSS pixel; first entry uses 100% when the complete
source fits and Fit otherwise. Select, Rectangle, and Pan are explicit geometry tools. Rectangular
geometry snaps to native source-image pixel boundaries by default for create, move, and resize;
Pixel snap is a Focus view-state toggle, and holding Alt during a drag temporarily inverts its current
setting. Snapping quantizes source-image edges while the persisted Hotspot contract remains normalized
floating-point bounds. Rectangle mode remains active after a successful draw so several Hotspots can
be created in sequence, while the newest rectangle becomes selected. While Focus owns the active tab,
Escape cancels the active draw/move/resize/pan gesture before mouse-up can commit it, and
Delete/Backspace removes the selected
rectangle from non-text-entry focus. Text-entry controls retain their ordinary editing keys.

Focus navigation remains independent from the underlying Stage or Interactable editor.

Geometry changes are session-local. Draw, move, resize, and delete participate in a local undo/redo
history, including Ctrl/Cmd+Z and Ctrl/Cmd+Y. While the Focus tab owns the active workbench group,
Focus captures those shortcuts at the window boundary regardless of whether DOM focus is on the
workspace root, toolbar, image stage, geometry handles, or document body, so they never also reach
project undo/redo. Inactive Focus tabs do not claim the shortcuts, and Terminal input remains outside
Focus shortcut ownership. Deleting required rectangle geometry removes the whole Hotspot entity from
the draft, while parent-editor composition shortcuts are suspended for the lifetime of Focus. `Done`
publishes geometry through one project command and therefore one project-level undo step. The session
captures the owner/source Asset relationship plus the source image identity used for image-space
coordinates. Before the geometry merge, `Done` verifies that the owner still references that Asset
and that the source path/content identity and image metadata still match. A stale-source mismatch
fails closed before project mutation and keeps the Focus session and local draft intact so the author
can cancel or restart against the current image. After that precondition succeeds, `Done` performs a
three-way merge against the geometry seen on entry and the latest Project geometry: untouched shapes
preserve concurrent changes, disjoint geometry edits compose, and conflicting edits to the same
shape—including move/resize versus concurrent deletion—fail closed. `Cancel` discards the draft.
Successful `Done` returns to the owning editor. Switching tabs may leave the focus session alive.
Entry and exit animation work is owned by
the mounted Focus workspace; unmount cancels pending RAF/timers so an inactive editor instance cannot
later commit/discard or run its return callback. Remount reconstructs the same retained session and
return endpoint instead.
A modified session registers as a strict current-shape serializable workbench draft under the owning
editor-session compatibility boundary; it does not define an independent draft version. Geometry,
selection, active tool, and camera state are synchronized into that recovery entry while the draft is
dirty. Recovery preserves a source-stale draft so it can still be explicitly discarded or inspected;
the source-identity guard above continues to prevent applying it to a replacement source. Malformed
draft payloads and retired Room-background Hotspot drafts are discarded. Closing the owning tab requires explicit apply/discard even when
another visual tab shares the same record save unit.

Hotspot semantic editing chooses a target rather than a Verb. Room targets include local Features,
other admitted subjects, and local Exits. Interactable targets additionally include the owning
Interactable directly. The target selector may also reference owner-qualified Features elsewhere in
the project when that is the intended semantic subject. Neutral Stage regions may receive a
Room-specific binding; new Interactable regions may target `owner`.

Room and Interactable editors also expose nested Feature editing: stable ID, label, compatible Trait
attachments, and compatible Property assignments. Feature mutation uses the ordinary command bus so
undo/redo, dirty state, dependency indexing, validation, and compilation remain atomic.

Focused Room preview remains passive and receives no world-Hotspot input. Full Play preview uses the
ordinary compiled runtime and publishes semantic clickable targets. The editor recorder stores the
accepted semantic selection/navigation input; it never stores pointer coordinates or a Hotspot ID.

## Runtime resources and rendering

Texture preparation may retain one-bit alpha occupancy in prepared CPU residency. Custom masks are
generated as binary runtime resources by the typed asset preparation pipeline. Both participate in
normal request coalescing, cancellation, reservation, residency, eviction, telemetry, structured
prefetch, and mandatory publication gates.

Residency accounting must stay exact: one bit per pixel in rows of whole bytes for alpha occupancy
(`ceil(width / 8) * height` CPU bytes), and `width * height` GPU bytes for a custom mask. The
`[hotspot-mask]` tests in `tests/assets/visual_asset_preparation_tests.cpp` check both.

World presentation resolves immutable Hotspot projections in authored reference coordinates. An
Interactable projection retains the owner occurrence and Visual selection, not a changing frame Asset.
Mandatory preparation retains CPU coverage for every selected frame; realization updates hit-target
leases and overlay textures from the same sample. Unsupported alpha coverage fails explicitly without
rectangle fallback. Custom hit geometry does not depend on highlight-source support. Default
and custom highlights bind through the strict `hotspot-overlay` Material contract. The alpha preset
requires only the renderer-owned source image at reserved stage 0; the custom-mask preset requires
that image plus the renderer-owned mask at reserved stage 1. Their clamp/filter policies and
premultiplied-alpha composition are contract-owned and cannot be replaced with authored texture
sources. Bounds, hover/press state, and source dimensions remain optional standard semantic bindings
that a custom shader may consume without being required to declare them. `none` highlights remain
semantically selectable and allocate no overlay resources. Overlay ordering does not change semantic
target identity.

Hotspot IDs remain an internal presentation/hit-test identity so hover, press, capture, draw ordering,
and generation replacement are deterministic. That identity terminates at the hit-test boundary and
is not published as Interaction context or runtime input.

## Pointer routing and semantic dispatch

Host pointer coordinates are projected through the committed presentation transform. Presentation
bars and non-image owner margins are rejected. Rectangle containment is half-open on right/bottom
shared edges while the global source-image edge remains reachable. Cross-owner precedence reuses the
committed world draw tuple; within one owner, higher `inputOrder` wins and Hotspot ID is the final
deterministic tie-break.

RmlUi/Layout admission runs before world hit testing. `StageInputController`
(`engine/src/stage_input.cpp`) owns the gesture. The primary mouse button or first active touch may
capture any target. The secondary mouse button may capture an Interaction subject, but not an Exit or a
Composition signal. Movement slop is eight host CSS pixels, and release must land on the captured target. UI admission changes, focus/window/touch cancellation, presentation replacement, reset,
pause, and shutdown clear transient hover/press/capture state without dispatching gameplay input.
Every committed presentation-generation change invalidates an existing pointer gesture even when an
identical Hotspot exists in the replacement frame.

On successful release, the controller returns the resolved semantic target:

- an `InteractionSubject` is dispatched through the same subject-selection input used by non-pointer
  selection; or
- a `RoomExitRef` is dispatched through the same selected-exit navigation path used elsewhere.

There is no `ActivateHotspotInput`, no Lua `Game.activate_hotspot`, no Layout
`Game.ui.activate_hotspot`, and no exact-Hotspot Interaction context. Generic Interaction invocation
cannot manufacture Hotspot identity because Hotspot identity is no longer part of Interaction
semantics.

Hotspots whose authored target is `none` are filtered before runtime presentation Hotspot projection.
Their conditions are not evaluated for pointer behavior, they allocate no world hit-test target, and
they cannot produce semantic selection or Exit navigation. Their authoring geometry remains available
to editor tooling for selection and later target assignment.

## Lua, preview, debugger, and tests

Lua `Game.run_action` accepts a map of stable Verb slot IDs to exact Character, Interactable,
or owner-qualified Feature subjects. Feature Properties are available through the typed
Feature Property helpers using `(owner_kind, owner_id, feature_id, property_id)`. A Feature reference
remains owner-qualified at every Lua/runtime boundary.

Runtime debug snapshots publish semantic clickable targets, not authored Hotspot definitions. A
clickable target is either a semantic subject plus label or a Room Exit plus label. Hidden, disabled,
absent, condition-false, or otherwise unavailable geometry does not publish an enabled target.

Preview command transport supports the same Feature subject shape used by runtime selection and
Interaction invocation. Recorder and authored-test playback store semantic `select-subjects`,
`run-interaction`, or `navigate` inputs. Two different Hotspots that map to the same Feature therefore
produce the same recorded/runtime subject identity.

Save state preserves named Interaction bindings, including owner-qualified Feature subjects, in
yielding Interaction frames and preserves Feature Property overrides. It does not persist Hotspot
invocation identity.

## Export and package behavior

Feature and Hotspot authoring data compile into strict `noveltea.compiled.project` format version 1.
Referenced images, shader variants, Materials, and built-in Hotspot resources are included by the
existing closure and package writers. Runtime-generated custom masks remain derived resources rather
than independent authoring assets.

## Verification

- `tests/core/spatial_stage_tests.cpp`: hit testing, masks and tolerance
- `tests/core/compiled_project_wire_tests.cpp`: compiled Features, regions and targets
- `tests/core/runtime_presentation_tests.cpp`: which targets a Room publishes
- `tests/host/game_host_tests.cpp`: selection through the host
- `editor/src/renderer/test/hotspot-*.test.ts`: Hotspot Focus sessions, commands and transitions
