---
title: Stages and spatial presentation
description: Stage ownership, transforms, cameras, composition, and spatial links to gameplay.
---

## Choose the presentation owner

A **Stage** is one spatial root: a 2D Canvas in logical reference units or a 3D World in world units.
A **Stage Node** is a hierarchical transform with optional visual, text, mesh, camera, input, anchor
or Layout attachments. Children inherit parent transforms. Use Nodes for scenery, not gameplay
identities. Screen UI belongs to Layouts.

For a normal 2D VN Room, use an inline Stage in the Room's ordered `stages` stack. Inline Stages
default to Canvas and slot ID `default`. An inline Stage without a Camera or explicit outputs
gets a default Camera; the Canvas `background` shorthand creates a full-reference background Node
unless bounds are supplied.
Use a standalone Stage when several Rooms share a set or when a spatial root needs independent
authoring. A Room may layer a 3D Stage beneath a 2D Stage.

A standalone Stage defaults to `room-local` (fresh occurrence on Room entry). Declare
`continuous` to retain the same Stage occurrence when both Rooms mount it, even if their slot IDs
differ. A continuous Stage is mounted at most once per Room; leaving all Rooms that mount it
releases it. Persistent gameplay state belongs in Properties and Locations, not live Stage handles.

## Geometry and camera

Canvas coordinates are Y-down in logical reference units; World coordinates are right-handed,
Y-up in meters. Bounds are local to their Node; a transform applies to the bounds and children.
For a 1920 × 1080 Canvas, a point at 50% width and 25% height is (960, 270). A rectangle at that
point can use `position: [960, 270, 0]` and bounds starting at (0, 0); avoid double offsets.
Rotation is in degrees; pivot is local, and scale applies around that pivot.

Canvas camera position is a **pan offset from the reference center**, not an absolute world point.
At reference size (W, H), frame a center (cx, cy) with position (cx − W/2, cy − H/2, 0).
Zero position centers the reference Canvas. Zoom changes framing; containment limits the view to
authored bounds. World Cameras look along local −Z. Select a Camera at the Room mount;
`inherit` retains the live camera on a continuous Stage, falling back to its primary camera when
necessary. Outputs target viewports or render surfaces in bottom-to-top order. The topmost
input-admitting viewport under the pointer owns picking even if it produces no hit; render
surfaces do not directly admit screen input.

## Visuals and Layouts

Visual Nodes draw images or Animations in their local bounds. Use `visualColor` for a solid fill,
`materialApplication` for reusable rendering appearance, and `sourceUv` for a normalized top-left
crop of the full source image. To preserve aspect ratio, for source size (iw, ih) and target
(w, h), contain uses scale min(w/iw, h/ih) with centered bounds; cover uses max(w/iw, h/ih)
and a centered source crop of normalized size (w/(iw × scale), h/(ih × scale)).
Stretch uses the full UV rectangle and target bounds. UV (u, v) in a crop (ux, uy, uw, uh)
maps into local bounds (x, y, w, h) as (x + w × (u − ux)/uw, y + h × (v − uy)/uh).
Regions outside the crop are clipped, not stretched to fill it.

Canvas draws sort by plane (background, content, overlay), then integer `painterOrder`.
For camera reference distance d, Canvas parallax scales pan by d/(d + zpos); `zzoom: true`
compensates the depth-dependent visual scale. World geometry uses spatial depth. Visual opacity, UV scroll per second,
and the visual clock are independent of gameplay state. Use the gameplay clock for paused
presentation and `unscaled-presentation` for visuals that continue on the unscaled clock.

A Canvas Node's `canvasLayout` attachment uses `mode: bounds` for a Layout following its
projected bounds or `mode: screen` for a screen-sized overlay; the attachment has its own order
and optional Condition. A World `layoutSurface` is a spatial panel.

## Connect geometry to gameplay

- A Room mount's `slotClaims` link Node paths to stable Room-local placement IDs, optional groups,
  and exact Interactable occupants. Preserve Instance Location independently. A Node without an
  occupant can remain a reusable placement. Shared continuous geometry may show sibling Rooms'
  occupants; Current Room Reachability determines interaction.
- Stage cast entries link a Character and presentation selectors to a Node path, independently of
  Character Location. The actor is realized at the Node origin and inherits its transform and
  Canvas order; position/scale the anchor, rather than assuming the Node bounds resize the actor.
  A conventional bottom-center attachment in a rectangle of width w and height h is a child
  Node at (w/2, h, 0). Use `anchor: true` for a named framing anchor.
- Scenic Input Regions belong to Nodes; Room `regionBindings` identify the mount slot, composition
  instance path, terminal Node path and region ID, then select a Room Feature, Exit, exact subject
  or inert target. Interactable regions belong to the Definition's presentation. For Stage
  regions, `bounds` covers the Node bounds, `rect` uses local units, and `normalized-rect`
  and `polygon` use top-left UV coordinates. `box` uses local 3D extents. Visual alpha and
  explicit Image masks restrict coverage; indexed masks require Nearest sampling and use red
  values 1–255 (zero red or zero alpha is background). Hit tolerance expands picking, not
  highlight geometry. See **Verbs and interactions** for eligibility and command dispatch.
- Drop Surfaces define admissible resting geometry; Rooms claim them in order. A successful drop
  commits the Instance's Stage-root transform and Location; it does not follow later motion of
  the source surface. Ordinary Room movement needs an authored slot, a dynamic placement or
  an admitted Drop Surface; an explicit no-presentation policy is available for off-stage objects.

## Reuse and motion

A **Composition** is a reusable Node subtree mounted inside a Stage or another Composition.
Use declared inputs to parameterize it and signals to expose semantic events; bind signals at the
Room mount to a Feature or Exit. Avoid reaching into private descendants for gameplay bindings.

A **Motion Track** is a seekable presentation timeline; a raster Animation is a timed visual asset.
Reactive Drivers (for example pointer parallax) are disposable post-track visual filters and do not
move gameplay hit geometry. Pure Stage resolution runs before Room resolution to derive presentation
from state; explicit desired presentation overrides take precedence. Cast, slot occupants and
Canvas Layout attachments have Conditions; derive ordinary scenic Node visibility from gameplay
state in a pure resolve hook. Resolve hooks must not mutate gameplay or yield. See the Lua
reference for callable APIs and a conditional visibility example.

For exact field shapes and checked examples, use the generated Rooms, Stages, Compositions,
Motion Tracks and Interactables references. Use static Stage/Room rendering to check framing,
then authored Tests for navigation and interaction behavior.
