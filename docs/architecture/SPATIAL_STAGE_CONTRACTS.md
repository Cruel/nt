# Spatial Stage Contracts

The rules every Stage follows: identity, coordinates, evaluation order, picking and dependencies.
They are backend-neutral. The types live in `engine/include/noveltea/core/spatial_stage.hpp`,
`spatial_math.hpp`, `stage_node_key.hpp`, `composition_contract.hpp` and
`feature_contract_graph.hpp`, all in the CMake target `noveltea_domain`.

For drawing a Stage, see [the renderer](../rendering/RENDERER.md). For models, see
[Models](../rendering/MODELS.md). For what a Room puts on a Stage, see
[World and Room presentation](WORLD_AND_ROOM_PRESENTATION_SPEC.md).

## Stages, Nodes and Compositions

- A **Stage** has one space (`canvas-2d` or `world-3d`), an ordered tree of Nodes, and ordered
  outputs. Each output names a Camera.
- A **Composition** is a reusable tree of Nodes, not an output. A Node that mounts one gets the
  Composition's roots as children.
- Sibling Node IDs are unique within their parent, not globally.
- **Attachments** give a Node its content. The allowed combinations come from
  `engine/contracts/stage-node-attachments.json`; see
  [ADR 0019](../adr/0019-stage-node-attachment-registry-and-exclusivity.md). In World, a Visual cannot
  use a Material; a Mesh can.
- Limits: 16 nested Compositions, 128 Node levels, 65,536 expanded Nodes per Stage. A mounting Node
  and the roots below it both count.
- A Composition cycle or missing dependency is an error, even in an unused Composition.

### Inputs and signals

A Composition may declare typed `inputs`, each with a default, and `signals` with typed payload
fields.

- A mount overrides only public inputs. Inside, a Node binds a field to an input, for example
  `{ "transform.position": "offset", "inputs.tint": "accent" }`. The second form passes a value to a
  nested mount.
- A binding from a `number` or `integer` input to a number, vector or color target may instead use a
  **Response Mapping** object: `{ input, from: [min, max], to: [start, end], curve? }`. `from[0]`
  must be less than `from[1]`; `to` may be inverted. The source is clamped to `from` and an optional
  curve (using the standard curve stops) is clamped to `[0, 1]`. Colors blend in linear light. Both
  `to` endpoints are validated against the target's legal and capacity ranges, `transform.scale`
  mappings cannot cross or reach zero, and colors with alpha below 1 are rejected wherever they
  reach emission tint or a Light color (directly or through nesting).
- A mount on a Stage may read an input from a Global Property with
  `{ kind: property, property: rain-level }`. The types must match: `number` also accepts an integer
  Property, `string` also accepts an enum, and an `enum` Property may only have values that the input
  lists. Room, Character and Interactable Properties are rejected, and so is a Property on a mount
  inside a Composition, which binds an input instead.
- A Property change applies at once. It is not checked against the parameters that the input reaches,
  so use a Response Mapping when a value could be out of range. A null Property shows the default.
- Values win in this order: desired override, resolve hook, mount value or Property, default. Clearing
  an override returns to the live Property, and an eased clear follows it.
- Focused previews have no session, so they show the Property's authored value.
- Motion Tracks may [animate an input](../engine/MOTION_TRACK.md#animated-composition-inputs) of a mount
  from outside. Every binding that reads the input follows it. Stage Controllers and Reactive Drivers
  cannot write inputs.
- Nodes inside a Composition are private. Nothing outside may write to them.
- The `set-composition-inputs` Scene step applies `resetAll`, then `clear`, then `set`. Clearing
  returns to the mount value, its Property or the default. A rejected step restores the old values and the Flow
  position. The step may [ease the picture](../engine/SCENE.md#easing-composition-inputs).
- Resource inputs use a typed reference, `{ $ref: { collection: assets, id: portrait } }`, so a string
  is never mistaken for one. A `text-style` input lists its `allowedStyles`.
- `wait-composition-signal` waits for a signal from one instance or from any instance of a
  Composition. The save keeps that selector, not the live occurrence. An old occurrence cannot
  satisfy a wait.
- A Room mount can bind a signal to a Feature or Exit. A waiting foreground Scene takes the signal
  first; otherwise only the Current Room acts on it.

## Identity

| Identity | Made of | Used for |
| --- | --- | --- |
| Authored | Stage or Composition ID and Node path | editing, validation |
| Durable (`StageNodeKey`) | presentation owner, mount slot, Composition instance paths, Node path | saves, commands, operations |
| Live (`StageOccurrenceId`) | number that is never reused | hits, caches, retained resources |

- Recomposition keeps an occurrence when its key, authored identity and parent are unchanged. A
  removed and remounted Node gets a new one.
- Never save an occurrence ID or keep a Node pointer after recomposition.
- **Room-local Stages** are the default. Each Room visit gets fresh occurrences.
- **Continuous Stages** (`continuity: continuous`) belong to `ContinuousStagePresentationOwner`, in the
  slot `continuous`. Mount order and Room aliases are not part of the key. A Room cannot mount the same
  one twice. Its desired state is cleared when no Room in the stack mounts it.
- **Inline Stages** are written inside a Room record and compiled as `room:<roomId>:<inlineId>`. They
  are always room-local. That prefix is reserved; ordinary record IDs may not contain a colon.
- `archetype:` identities are reserved in the same way.

## Spatial conventions

- Matrices are column-major with column vectors. A local matrix is
  `T(position) * R * S * T(-pivot)`; world is `parent * local`.
- Authored rotation is in degrees, applied as `Ry * Rx * Rz`. Evaluation uses normalized quaternions
  and shortest-path interpolation.
- Non-finite and degenerate transforms fail. Negative scale is allowed.
- **Canvas** is Y-down in reference pixels. Draws sort by presentation plane, then painter order. With
  reference distance `d`, parallax is `d / (d + zpos)`; the denominator must be positive. `zzoom`
  cancels the size change caused by depth.
- A Canvas camera at `[0, 0, 0]` centers the reference canvas. Its position is a pan from that center,
  not a point measured from the top left.
- **World** is right-handed, Y-up, in meters. Cameras look along local -Z. Clip depth is [-1, 1]; only
  the bgfx layer converts it.
- A camera takes position and orientation from its Node. Scale and shear do not affect the
  projection.
- A box Mesh is centered on its origin. A plane Mesh lies in local XY at Z=0. World UVs start at the
  top left.
- Opaque geometry draws first. Transparent and billboard geometry draws far to near with stable ties.

### Model Sockets

`modelSocket` on a World Node places it in the frame of one Node of its immediate parent's Model, or of
an exact Stage Cast entry anchored on that parent. It names `{binding}`, a Node binding of the Model
Asset, or `{bone}`, a canonical Humanoid Rig bone, and optionally `{cast}`, the `StageCastEntry` ID in
the same Stage whose `node` equals the immediate parent path. Ownership is never inferred from a shared
anchor Node. Plain glTF names and indices are rejected, because a reimport can move them.

- World transform: parent world, then (for cast sockets) the realized cast actor transform including
  its profile alignment offset and placement scale once, then the joint relative to the Model, then the
  Node's own transform with its pivot. Inverse binds play no part. Reflection and shear pass through.
- The joint is the [authoritative pose](../rendering/MODELS.md#pose-layers). Drawing, picking, Controller
  queries, Colliders and Drop Surfaces all use it. Controller bones, smoothing and springs do not move it.
- `evaluate_stage()` with samples resolves sockets from parent to child and reuses one pose per Model in
  that call. Code that multiplies the hierarchy itself must include `EvaluatedStageNode::socket_joint`
  (and for cast sockets, the `EvaluatedStageNode::socket_owner` actor's local transform before it).
- Without pose inputs, or while a cast occurrence is absent, hidden or using a 2D profile, a socketed
  subtree is `socket_unresolved`. Realization, lights, spatial targeting, audio playback and listener
  election are suppressed, and stale pointer captures are canceled rather than transferred to a
  replacement occurrence. Child desired state is retained and disposable resources are recreated on return.
- A cast socket is validated against every reachable 3D profile of the cast Character (including its
  poses, idles, expressions and gestures clip-tracking blocks). Cast sockets are forbidden inside
  Compositions and Canvas2D Stages.
- At most eight sockets lie on one path, counting parents of a spawned subtree.
- Gaze, IK and `lookAt` cannot target a Node that follows a socket, or an output Camera that does. Models
  are solved first. Commands and Load reject such a target.
- The joint and its ancestors are tracked, with the same limits as
  [`modelNode`](../rendering/MODELS.md#picking).

## Evaluation order

Each layer changes only the channels it writes:

1. Authored value, including Stage and Room `resolve` changes
2. Desired override (saved)
3. Inherited Camera offset (saved), added to the position
4. Motion Track, replace
5. Finite operation
6. Motion Track, additive
7. Stage Controller and other disposable samples
8. Parent transform
9. Reactive Drivers, for drawing only

A Camera lens (`CameraLens`) has fewer layers: the authored or resolved value, the desired override (saved),
a finite operation, then the Stage Controller. `bind_desired_camera_lenses()` writes the override into the
mounted Camera, so readers see one committed value, and keeps the value under it in `underlying_lens`.

`solve_stage_look_at()` turns a `lookAt` into one parent-local rotation before the write. It reads layers 1 to
3 of the Node, its parents and its target from the published `StageSnapshot`, or the current draft in a
resolve hook. `solve_aim()` does the math for Scenes, resolve hooks and Stage Controllers. It aims from the
transformed pivot, corrects for scaled and mirrored parents and checks the result with `camera_world_pose()`.
Saves hold only the rotation.

Additive samples add positions, multiply rotations base-then-delta, and multiply scale. Pivot and
visibility only replace. Layers 4 to 9 are never saved, except terminal values an operation commits
and the exceptions in [Motion Track](../engine/MOTION_TRACK.md#live-realization-scene-cues-and-persistence).
Models add their own [pose layers](../rendering/MODELS.md#pose-layers).

Stage Controllers follow [ADR 0010](../adr/0010-stage-controllers-and-activities.md). A
Controller's `hudLayout` is a Stage dependency like its script, but mounts nothing. See
[HUD Channel connections](../ui/LAYOUT_MOUNTS.md#hud-channel-connections).

### Output names and Camera Selection

A viewport output may have an `id`. A surface output is named by its `surface` and cannot have an `id`.
Both kinds of name share one namespace per Stage, and a duplicate is an error in the Editor schema,
native authoring, the compiled decoder and Stage validation.

- An omitted selector means the first authored viewport, even when it is hidden. A Stage without a
  viewport rejects it.
- `resolve_stage_output()` turns a selector into a `StageOutputKey`. The key of the first viewport is
  empty, with or without its `id`, so both forms reach the same entry. Never store an output index,
  an occurrence or a Camera as the identity.
- A `resolve` hook selects a Camera with `noveltea.stage_presentation.set_camera`. It takes a public
  Camera Node of that Stage and changes only the draft. A Room hook overrides a Stage hook, and both
  override the authored output, the Room mount `camera` and the inherited baseline.
- A drafted Camera never becomes the inherited baseline.

A live Camera Selection is a layer in `SessionState` (`StageCameraSelections`), one per physical mount,
output and selection owner. `SessionState::set_stage_camera()` is the only writer, also for Load. The
first of these that exists decides each output:

1. The innermost Scene or Dialogue invocation. A Dialogue suspended by a Handoff keeps its layer but takes
   no part until it resumes.
2. The current Room visit
3. The continuous Stage
4. The Session
5. The resolved mount: `resolve` hooks, then the Room mount `camera` or the inherited baseline
6. The authored output

- Layers change only which Camera an output uses, never the baseline or a Node.
- A layer ends with its owner or its physical mount, whichever comes first. Discarding a handed-off
  Dialogue removes its layer.
- A Save File stores the layers in `presentation.stageCameras`. A record without `output` is for the first
  authored viewport. Load rejects a primary viewport saved with its ID, an unknown output or Camera, and an
  owner that the mount does not accept.
- The first visible viewport in authored order decides the implicit Audio Listener and the `activeCamera`
  gaze target. Surface outputs never do. Gaze uses the selected Camera for every output of the mount, so a
  Model has one pose.

### Inherited Camera

Each continuous mount stores its baseline primary Camera (`InheritedStageCamera`), apart from desired
overrides and Camera Selections. A Room mount that names a Camera replaces the baseline and drops the
offset. A Room that uses `camera: inherit` keeps the baseline. A fresh mount uses the authored primary
Camera. `resetContinuous` and unmounting discard the baseline.

- The offset keeps the baseline Camera at its world position when the next Room places its parent
  elsewhere. It is in the parent's local space and is computed once per handoff. Recomposition in the
  same visit keeps it. An invalid or singular parent fails admission and leaves the source as it was.
- Setting or clearing the position, resetting the transform, a committed replace position and Controller
  `commit_transform()` consume the offset. A committed additive position adds it to its base first. Other
  channels, transient motion and rejected writes keep it.
- Controller reads and drawing share `committed_transform()`, so reading and committing never moves the
  Camera.
- A Save File stores `presentation.inheritedStageCameras` only for a mount whose baseline is not the
  authored primary Camera or that has an offset.

## Tone mapping

Standalone and inline Stages default to `none` in Canvas2D and `aces` in World3D.
Each Stage output selects `colorPipeline: sdr` (default) or `hdr` independently on both viewport
and Render Surface targets. SDR-only Canvas2D accepts only `none`; Canvas2D with at least one HDR
output accepts `none`, `aces` and `reinhard`, applied only to its HDR outputs while SDR siblings
remain unchanged. World3D accepts `aces`, `reinhard` and `none`. A World SDR output applies the curve
to each lit draw; a World HDR output applies it once to the completed image, unlit artwork included.
Source and compiled Stage fields may stay sparse. The Inspector’s reset removes the field and shows
the effective default. Save Contracts omit each space’s default and strip `colorPipeline: sdr`,
hashing `hdr` and non-default curves while preserving existing hashes. Pure Canvas HDR requires no
`compiledFeatures` entry or `spatial-3d`. Reachable custom `engine-2d` or `engine-3d` fragments on
an HDR output must certify `shaderOutput: sdr-and-linear-hdr` (`spatial.hdr_incompatible_material`).

An HDR output may add `bloom`, glow from its bright visible pixels. No block means no bloom and no
cost. An empty block enables the defaults and changes the Save Contract; explicit defaults hash like
the empty block. Bloom on an SDR output is invalid, and an output that falls back to SDR skips it.

| Field | Default | Range |
| --- | --- | --- |
| `threshold` | 1 | 0–64, linear light |
| `softKnee` | 0.5 | 0–1, as a fraction of the threshold |
| `intensity` | 0.8 | 0–16 |
| `scatter` | 0.7 | 0–1, weight of each wider level |

## Lights

- Only `world-3d` Nodes may carry a Light, one each: hemisphere, directional, point or spot. Colors are
  authored in sRGB and evaluated in linear RGB.
- A light affects only its own mounted Stage. Its position and direction come from the Node's world
  transform (local -Z), never from a billboard matrix.
- Limits: 8 direct lights, 1 directional shadow and 2 spot shadows. Shadow casters are kept first,
  then directional lights, then authored order. A light over a shadow limit still lights the scene.
- `spatial.light_cap_exceeded` is reported once per Stage mount and revision.
- Kind and shadow settings are fixed at authoring time. `enabled`, colors, intensity, range and cone
  angles can change. `set-stage-light` patches merge into a saved override; an empty patch clears it.
  Controller patches are not saved unless committed.
- Blended geometry never casts a shadow. Asking for one is an error on a Mesh, and the warning
  `spatial.blend_model_shadow_ignored` on a Model. Unlit model slots neither cast nor receive.

Shading and material rules are in [ADR 0015](../adr/0015-world3d-lighting-materials-and-shadows.md) and
[Shader](../engine/SHADER.md).

## Flattened groups

A Canvas Node with `flatten` draws its children into one image. It may add one Material for the whole
group. World Nodes cannot flatten. Groups can nest four deep in one output
(`stage.flatten_depth_capacity`).

Without `flattenBounds`, the group draws in Stage output coordinates, so its image covers the output.
`flattenBounds` gives the group its own frame instead:

- The rectangle is in the Node's local space, needs a positive size, and keeps its edges within
  ±1,048,576. Content outside it is cut off.
- The image, its UVs and the Material's paint size come from that rectangle alone. Moving the camera or
  Node, or drawing partly off screen, does not change them.
- The Inspector can set it once from the bounds of the current children. Nothing refits it later.
- Input Regions ignore it.

## Compositing

`compositing` changes how a finished drawable reaches the screen, never its Material. The color matrix
applies first, followed by emission, blur, the Visual Mask, opacity and the Blend Mode.

### Blend Mode

`blendMode` sets how a drawable combines with what is already drawn: `normal` (default), `add`, `screen`
or `multiply`.

- Targets are Canvas and World Visuals, Meshes, and flattened Canvas groups. On a flattened Node it
  applies once, to the finished group; put a drawable in a child Node to blend it inside. Stage Text
  blends only through a group. Models and Layout Surfaces cannot use it.
- Modes other than `normal` need a blended Mesh: `transparent: true`, or a Material with
  `alphaMode: blend`. Otherwise validation reports a Blend Mode error. World Visuals with an Engine3D
  Material follow the same Material rule.
- `multiply` keeps the coverage underneath, so it leaves empty pixels empty.
- Colors combine premultiplied in the output’s drawing space, display-referred for SDR and linear for HDR.
- An absent, empty or `normal` value does not change the Save Contract.

### Child clip

`clip` is a Node-local rectangle, with the same limits as `flattenBounds`, that cuts the drawing of the
Node's descendants. Canvas only.

- It works on any Canvas Node, including an empty container. The Node's own drawable stays whole. The
  other Compositing fields still need a drawable or a flattened group.
- Clips of all ancestors intersect. Input Regions and other gameplay geometry are never clipped.
- A clip is a pixel rectangle, so it must stay aligned with the axes of its frame; quarter turns are
  fine. To turn or shear a clip, set `flatten` and `flattenBounds` on that Node or one above it.
- A pose, Motion Track, Reactive Driver, transition or later write that could turn an unisolated clip is
  refused with `spatial.clip_requires_isolation`, and the Stage keeps its previous state. The clip is
  never widened to a bounding box.

### Color matrix

`colorMatrix` holds 20 numbers: rows R, G, B, A over `(r, g, b, a, 1)`. The Inspector's brightness,
contrast, saturation, hue and tint controls only calculate this matrix; it is all that is stored.

- The matrix works on straight RGBA. SDR clamps each channel to 0–1. HDR keeps linear highlights,
  floors negative RGB at zero and clamps alpha to 0–1. Transparent input stays empty.
- Targets are the Blend Mode targets. A flattened group is graded once, after its children.
- Drawable opacity, including the alpha of a flat color, applies after the matrix. Opaque and masked
  World draws keep their alpha.
- Direct drawables need no extra surface.
- A custom fragment shader cannot be graded, on a drawable or as the group's Material
  (`spatial.color_matrix_custom_fragment`). On Canvas a custom vertex or varying stage counts too. Grade
  a flattened parent instead.
- The identity matrix does nothing and does not change the Save Contract.

### Emission

`compositing.emission` adds light on HDR outputs. For example,
`emission: {tint: "#ffcc80", strength: 3, mask: {image: sign, channel: g}}` lights the green
channel’s region. The optional mask reads an Image Asset numerically in artwork UVs, following
deformation. Without a mask every pixel receives weight 1.

- Use a Canvas or World Visual, a World Mesh without a Material, or a flattened Canvas group.
  A group emits once on its sharp result, including Stage Text. For a custom fragment, including
  one on the group itself, put emission on a parent with engine-controlled shading.
- For post-matrix straight linear RGB `C`, the result is `C + C × mask × linearTint × strength`.
  Alpha stays unchanged. Black stays black. Screen and Multiply limit source highlights.
  SDR and HDR fallback skip this contribution. Engine3D Materials keep their own emission.
- An empty block selects white opaque sRGB tint, strength 1 and full coverage. Strength ranges
  from 0 to 64. Mask channels are `r` (default), `g`, `b` and `a`. The Save Contract distinguishes
  absence, defaults and explicit zero. Zero still reserves group shading and the declared image.

### Visual Mask

`mask` hides artwork with one channel of an Image Asset (`image`) or of a live [camera feed](#camera-feeds)
(`output`). It needs exactly one of the two; everything else is optional.

| Field | Default | Meaning |
| --- | --- | --- |
| `channel` | `a` | `r`, `g`, `b` or `a`, read as stored linear data |
| `coordinates` | `artwork` | `artwork` follows the drawn image's UVs. `local` stays fixed in the Node's space |
| `offset` | `[0, 0]` | Fractions of the artwork (y down), or Node-local units along the Node's axes |
| `scale`, `rotation` | `[1, 1]`, `0` | Size against the base rectangle and turn in degrees, both around the mask's center |
| `invert` | `false` | Swaps shown and hidden |
| `coverage` | `continuous` | `continuous` uses the value as is. `threshold` compares it with `cutoff` |
| `cutoff`, `feather` | `0.5`, `0` | Values at or above the cutoff show. A feather is a smoothstep of that full width around it |

- The mask starts exactly on the artwork, or on the Node-local bounds. `sourceUv` and scrolling move the
  artwork's texture, not the mask.
- Outside the mask rectangle the value is 0 before `invert`, so an inverted, offset mask cuts a hole and
  leaves the rest visible.
- Targets are the Blend Mode targets. A flattened group is masked once, after its children, and needs
  `flattenBounds` for `local` coordinates (`spatial.visual_mask_requires_bounds`).
- A masked Mesh must be transparent, or use a Material with `alphaMode: blend`. A masked World draw
  sorts with the other blended draws.
- A custom fragment shader cannot be masked, with the same limits as the color matrix
  (`spatial.visual_mask_custom_fragment`). Mask a flattened parent instead.
- The image is mandatory: a Stage does not appear until it is loaded, and never unmasked.
- A live mask samples the surface as stored, so its RGB is premultiplied: half-transparent white gives 0.5
  through `r`. `flipX` and `flipY` mirror the image inside the mask rectangle.
- Direct drawables need no extra surface. Video alpha masks and Input Regions are independent.

### Blur

`blurRadius` (0–64) softens a finished flattened group. It is a Gaussian with a sigma of a third of the
radius, cut off at the radius.

- Only a Canvas Node with `flatten` can blur (`spatial.invalid_blur`). The group's Material and color
  matrix run first, on the sharp image; the mask then cuts the blurred one, so nothing leaks past it.
- The radius is in the group's drawing frame: Node-local units with `flattenBounds`, so it scales with
  the Node and the camera, and Stage output units without.
- `flattenBounds` and child clips cut the content before the blur. The blur itself spreads past them.
  Clips of ancestors still apply. The mask stays on the unblurred artwork.
- Content just outside the output still spreads into it.
- One output can blur four groups at once (`stage.blur_group_capacity`). Radius 0 costs nothing
  unless something may [raise it at run time](#attachment-parameters).
  [Renderer](../rendering/RENDERER.md#blur) has the resolution steps and surface cost.

Eligibility, the mode list, the mask options and the blur limit come from
`engine/contracts/stage-node-attachments.json`. Further compositing and deformation features are planned in
[Compositing and grid deformation](../rendering/plans/COMPOSITING_AND_GRID_DEFORMATION.md).

## Deformation

`deformation` bends what a Node draws, and leaves its Material alone. It moves the vertices of the
Node's [grid mesh](#grid-mesh), so a `gridMesh` is required (`spatial.deformation_requires_grid`). The
target is a Canvas or World Visual, the finished image of a flattened group, or a World
`plane` Mesh. Boxes, Models and Layout Surfaces cannot deform.

One Node has one behavior. `sway` swings the drawable along one direction and grows away from an
anchor. The others are [Weighted transform](#weighted-transform),
[Bend, wave and expand](#bend-wave-and-expand), [Displacement map](#displacement-map) and
[Interactive ripple](#interactive-ripple).

| Field | Default | Meaning |
| --- | --- | --- |
| `kind` | required | `sway` |
| `direction` | `[1, 0]` | Direction in the Node's own space: y down on Canvas, y up in World3D. Only the angle counts |
| `amplitude` | `0` | Farthest movement, in Node-local units, which are metres in World3D. `0` draws the flat shape |
| `frequency` | `0.5` | Swings per second. `0` holds the shape that `phase` gives |
| `phase` | `0` | Start of the swing, in degrees |
| `tilt` | `0` | Degrees toward local +Z on a World plane. At 90° the swing moves entirely in depth |
| `anchor` | `[0.5, 0]` | Resting point on the drawable, from top left `[0, 0]` to bottom right `[1, 1]` |
| `clock` | `gameplay` | `gameplay` stops while the game is paused, `unscaled` does not |
| `influence` | none | `image` and `channel` (`r`): 0 holds a point still, 1 moves it fully |

- The line through the anchor along the direction stays still. Movement grows with the square of the
  distance from it and reaches the amplitude at the farthest corner.
- Movement happens in the Node's space, before its transform, its parents' and the camera. Influence
  uses whole-drawable coordinates, so `sourceUv` does not move it.
- A flattened group needs `flattenBounds` (`spatial.deformation_requires_bounds`), so the camera cannot
  change its shape. Blur padding preserves the same artwork UVs and movement amplitude.
- One influence image per Node, read as linear data with linear filtering at full size. Pack up to four
  weights into its channels. It is mandatory, like a mask image.
- A custom fragment shader works. A custom vertex or varying stage does not
  (`spatial.deformation_custom_vertex`); deform a flattened parent instead, or use the
  engine's vertex shader in World3D.
- On a World plane, every camera, shadow and MToon outline uses the moved shape. Opaque and alpha-tested
  planes cast it; blended planes cast no shadow. An `artwork` mask follows deformation. A `local` mask stays fixed in the Node’s frame.
- The swing starts when the Stage is mounted. Saving keeps it going; loading or mounting again restarts
  it. Every output of one mount shows the same moment.
- Input Regions, `sampleVisualAlpha` and highlights keep the flat shape.
- Direct Visuals need no extra surface. Enclosing groups make room for the full movement; explicit
  `flattenBounds` still cut.

### Weighted transform

`weightedTransform` moves up to four parts of one drawing on their own, such as a brow, a cheek, a lip
and a jaw. The influence image is required (`spatial.deformation_requires_influence`), and its channels
`r`, `g`, `b` and `a` are the weights of the slots of the same name:

```yaml
deformation:
  kind: weightedTransform
  influence: { image: face-weights }
  r: { pivot: [0.3, 0.2], rotation: 8 }
  g: { translation: [0, 6], scale: [1, 1.1] }
```

| Slot field | Default | Meaning |
| --- | --- | --- |
| `pivot` | `[0.5, 0.5]` | Fixed point, from top left `[0, 0]` to bottom right `[1, 1]`. May lie outside, from -16 to 16 |
| `translation` | `[0, 0]` | Movement in Node-local units: y down on Canvas, y up in World3D |
| `scale` | `[1, 1]` | From -1024 to 1024. A negative value mirrors |
| `rotation` | `0` | Degrees, in the direction the Node itself turns |

- Each slot scales, then turns, then moves. It always starts from the undeformed point, so slots never
  build on each other and their order does not matter.
- The movements are blended by weight. Below a sum of one, the rest of the weight keeps the point at
  home. Above one, the weights are divided by their sum. A point without weight stays still.
- Only slots that are present count. An image without an alpha channel reads as full alpha, which is
  harmless unless there is an `a` slot. An empty slot (`b: {}`) does count, and holds its area still.
- It has no movement of its own, so it takes no `clock`, and `influence` takes no `channel`. Animate the
  slot parameters instead.
- The drawing stays in its plane. A mirrored slot on a lit World plane keeps facing the same way, and
  its normal map is mirrored with it.
- Everything else listed for `sway` applies: grid, bounds, Materials, shadows, outlines and picking.

### Bend, wave and expand

These take the same optional `influence` as `sway`, and everything else listed for `sway` applies.
Ranges are in the contract's `parameters.descriptors`. Each kind at its defaults draws the flat shape.
Directions, the turning direction and lengths are Node-local: y down, clockwise and logical units on
Canvas; y up, counter-clockwise and metres in World3D. Pivots are fractions of the drawable, y down,
and may lie outside it, from -16 to 16.

| Field | Default | Meaning |
| --- | --- | --- |
| **`bend`** | | Curls the drawable about a line through `pivot`, at a right angle to `axis` |
| `axis` | `[0, 1]` | Direction along the stem. Only the angle counts |
| `pivot` | `[0.5, 0]` | The line that stays still |
| `angle` | `0` | Turn at the farthest corner, in degrees, from -360 to 360 |
| `falloff` | `1` | The turn is `angle` × (distance / farthest distance)^`falloff`. Higher values keep more of the stem straight. From 0.0625 to 16 |
| `tilt` | `0` | `0` curls in the plane. `90` curls toward the front, like a page |
| **`wave`** | | Sends a sine along `direction` and moves points across it |
| `direction` | `[1, 0]` | Direction of travel. Only the angle counts |
| `amplitude` | `0` | Farthest movement |
| `wavelength` | `100` | Length of one cycle, at least 0.001 |
| `speed` | `0` | Travel per second. Negative runs backward, `0` holds the shape |
| `phase` | `0` | Degrees at the middle of the drawable when it is mounted |
| `tilt` | `0` | `0` moves points in the plane, a quarter turn from `direction`. `90` moves them toward the front, like a flag |
| `clock` | `gameplay` | As for `sway` |
| **`expand`** | | Scales about `pivot`, for breathing |
| `pivot` | `[0.5, 0.5]` | Fixed point |
| `scale` | `[1, 1]` | Size on each axis at full strength, from 0 to 1024 |
| `strength` | `1` | From 0, the resting size, to 1 |

- A bend curls both sides of its line the same way. Points keep their distance from the line, and it is
  a curl by distance rather than an exact circular arc.
- Movement toward the front shows in World3D. Canvas looks straight at it, so there only the part in
  the plane is visible.
- `bend` and `expand` have no movement of their own and take no `clock`. Animate their parameters.

### Displacement map

`displacementMap` moves each point by a color. The influence image is required
(`spatial.deformation_requires_influence`) and is read as linear data. Each color channel means
2 × value − 1, so black moves fully backward, white fully forward.

| Field | Default | Meaning |
| --- | --- | --- |
| `channels` | `[r, g, b]` | The color that moves x, y and z. A color may be used twice. Alpha cannot be used here |
| `amplitude` | `[0, 0]` | Movement on x and y for a full channel, in Node-local units. Negative reverses |
| `depth` | `0` | The same toward the front. Visible in World3D only |
| `alphaInfluence` | `false` | Alpha scales the movement: 0 holds a point still |
| `uvOffset` | `[0, 0]` | Moves the image over the drawable, in fractions with y down, from -1024 to 1024 |
| `uvScale` | `[1, 1]` | Size of the image on the drawable about its middle, from 0.001 to 1024 |
| `uvRotation` | `0` | Degrees, in the direction the Node itself turns |

- No 8-bit value is exactly neutral: 127 and 128 move by 1/255 of the amplitude in opposite
  directions. Use `alphaInfluence` where an area has to stay perfectly still.
- Outside the image its edge color continues.
- It takes no `clock`, and `influence` takes no `channel`. Animate `uvOffset` to scroll the field.
- Everything else listed for `sway` applies.

### Interactive ripple

`interactiveRipple` evaluates one stateless analytic radial disturbance around an authored point or
the pointer, with no persistent simulation state. It takes the same optional `influence` and `clock`
as `sway`.

| Field | Default | Meaning |
| --- | --- | --- |
| `centerMode` | `parameter` | `parameter` uses `center`; `pointer` tracks the resolved local pointer |
| `center` | `[0.5, 0.5]` | Ripple center in artwork fractions (y down), from -16 to 16. Preserved independently of `centerMode` |
| `radius` | `100` | Outer falloff radius in Node-local units, at least 0. Movement is zero at and beyond `radius` |
| `amplitude` | `0` | Peak displacement in Node-local units |
| `wavelength` | `100` | Length of one cycle, at least 0.001 |
| `speed` | `0` | Radial travel per second. Negative runs inward, `0` holds the shape that `phase` gives |
| `phase` | `0` | Phase offset in degrees |
| `clock` | `gameplay` | As for `sway` |

- On Canvas, points move radially within the plane. On a World plane, points move toward the front
  (`+Z`), with corrected lighting, silhouettes, shadows and MToon outlines through the shared
  displacement evaluator.
- In `pointer` mode, the topmost eligible input-admitting viewport containing the pointer resolves
  one undeformed local artwork UV per occurrence (via inverse Canvas projection or World plane ray
  intersection without a new depth or visual-occlusion query). That local point is reused across all
  other cameras, live feeds, shadows and outlines. Fitted video uses the visible content rectangle.
  Pointers in its empty margins produce no ripple.
- Display-only cameras and surface outputs never acquire pointer authority. An admitted viewport
  miss never falls through to a lower camera. Blocking UI, active capture, an absent or departed
  pointer, a pointer outside the drawable, or a static scrub without an explicit preview pointer all
  produce neutral output.
- Input Regions, visual-alpha picking, Replay and gameplay signals remain independent of the effect.

### Attachment parameters

Number, vector and color settings that may change at runtime are declared once, in the contract's
`parameters.descriptors`: attachment, behavior, path inside the attachment, type, unit, range, default
and permitted writers. An address is attachment, behavior, an optional influence channel, and
parameter. The Inspector, both validators, the decoder and Save Contract defaults all read these
descriptors. The blur radius, the mask's offset, scale, rotation, cutoff and feather, the emission
tint and strength, every number of every deformation kind, the gain and pitch of an
[Audio Source](../runtime/AUDIO_PLAYBACK.md#audio-sources), and `simulationSurface.timeScale` use them.

Run-time writers all name a parameter by its canonical path, which joins the address parts with dots:
`compositing.blurRadius`, `compositing.mask.cutoff`, `deformation.sway.amplitude`, `deformation.weightedTransform.r.rotation`. Vectors are `[x, y]`,
or `{x=, y=}` in Lua. `compositing.emission.tint` is an opaque sRGB `[r, g, b]` from 0 to 1, or
`{r=, g=, b=}` in Lua, and binds to a `color` input whose value is opaque. Motion Tracks blend it in linear light and
only replace it. Additive tracks, oscillation and Reactive Drivers take numbers and vectors, so they
refuse it. `compositing.emission.strength` accepts every writer. Keep `strength: 0` to start dark: the
mask stays loaded and the group stays shaded, so a writer can raise it later.

- **Composition binding:** the path is the binding target. Each occurrence gets its own value.
- **Motion Track:** a `stageParameter` keyframe lane, or an `oscillate` segment of kind `parameter`.
- **Scene and Lua:** `set-stage-parameters` and `noveltea.stages.set_parameters` merge a sparse patch
  into the saved override. An empty patch clears it. Zero is a value, not an absence.
- **Stage Controller:** `node:parameter(path)` reads the evaluated value, `node:set_parameters(patch)`
  applies disposable frame-local overrides (innermost controller wins), and `node:commit_parameters(patch)`
  queues a durable Ambient-batch override (an empty patch clears). Invalid patches reject atomically
  without partial state, enforcing stale handles, ownership, private Compositions, transients and Activity
  restrictions.
- **Reactive Driver:** a `stageParameter` driver applies visual-only scalar or `[x, y]` offsets after
  controller overrides, staying neutral on static scrub and out of saves and picking.

A Node must already carry the setting: a mask for `mask.*`, `emission` for `emission.*`, an `audioSource` for `audioSource.*`, a `simulationSurface` for `simulationSurface.timeScale`, the same deformation kind, the
same slot for `weightedTransform.*`, `flatten` for blur.
Anything else is refused before publication, as is a value outside its range. Values apply in this
order: authored or bound, saved override, replacing tracks, finite operations, additive tracks,
Stage Controller overrides, and Reactive Driver offsets. Blends
may leave the range on the way; the result is clamped back into it. A committing operation saves the
clamped value, so playing and skipping end the same.

A group whose blur can change while shown reserves filter surfaces for the full 0–64 range, even at
radius 0, and counts toward the four blurred groups. Writers are a bound or saved radius, an ambient
track, a running finite operation, a Reactive Driver targeting `compositing.blurRadius`, and a
same-scope Stage Controller. Capacity is therefore refused when the revision is published,
never in the middle of a tween.

## Grid mesh

The single `gridMesh` field subdivides what a Node draws, without changing how it looks:

- **Canvas or World Visual:** the artwork itself, including billboards. No isolation or extra surface.
- **Canvas Node with `flatten`:** the group's result, even when the Node also has a Visual.
- **World plane:** a `plane` Mesh, with or without a Material or Layout panel.

Nothing else may have one. The hosts, limits and suggested sizes are in
`engine/contracts/stage-node-attachments.json`. Each axis takes 1 to 255 cells, and
`(columns + 1) × (rows + 1)` may not pass 65,535, because indices are 16-bit and WebGL2 reserves
`0xffff`. So 255 × 254 fits and 255 × 255 does not.

Grid coordinates cover the whole drawable and ignore source cropping, atlas placement and the camera.
Input Regions and picking always use the flat shape. Geometry is transient, and a frame that needs more
than is available is refused with `stage.transient_capacity`. Several large World planes, or one with
shadows or an outline, can reach that limit.

## Input Regions

A Node has one `inputRegion`, or up to 128 uniquely named `inputRegions`, not both.

- Shapes: local `rect`, `normalized-rect`, `polygon` with 3 to 128 normalized vertices, and `box` in
  World. A region with no target, signal or Layout panel does nothing.
- `hitTolerance` is 0 to 64 reference pixels, for planar regions only. An exact hit always beats a
  tolerance hit.
- `alphaMask` names an Image. `maskMode` is `alpha`, `alpha-or-luminance` or `indexed`. Indexed masks
  need Nearest sampling and a `maskIndex` from 1 to 255; zero is background. One Node cannot use the
  same key twice.
- `sampleVisualAlpha` tests the Node's own frontmost image instead of a mask; the two are exclusive. A
  point counts when its sampled alpha is at least `alphaThreshold`.
- `highlight` is `none`, `default` or `material`. The highlight uses the same undilated mask as
  picking, on sampler stage 1; the owner's texture stays on stage 0.
- A region may follow an animated Sprite or a [Model Node](../rendering/MODELS.md#picking).
- A mask or visual-alpha highlight needs a region aligned with the raster it belongs to.

Interactables declare regions in the same form; see [Interactable](../engine/INTERACTABLE.md).
Semantic targets and dispatch are in
[Hotspot authoring](HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md).

### Picking

1. Screen UI and blocking input modes take the pointer first.
2. The topmost output that admits input and contains the pointer is chosen, even if nothing in it is
   hit. Render-surface outputs never take screen input.
3. World picking casts a ray through the same camera and geometry used for drawing. Opaque draws block
   hits; transparent draws and billboards do not.
4. Hits sort by region priority, then distance, then authored order. A missing alpha sample means no
   hit.

Picking uses the admitted neutral frame: no Reactive Drivers, and none of the disposable Model poses
listed in [Models](../rendering/MODELS.md#picking). Only the Current Room can turn a hit into a gameplay
target. A hit is converted to a stable target before dispatch, so replays do not need coordinates.

Editor selection is separate. It picks visible content, including decoration.

## Colliders

`colliders` lists 1 to 128 uniquely named query shapes on a Canvas or World Node, in a Stage or an authored
Composition. They draw nothing, block nothing by themselves and do not make a Canvas Stage use 3D.
Only Stage Controllers query them.

| Shape | Space | Fields |
| --- | --- | --- |
| `rectangle`, `circle` | Canvas | `center` (two numbers), then `size` (`[width, height]`) or `radius` |
| `capsule` | both | `center`, `radius`, `height` along local Y, caps included; on Canvas, center Z is 0 |
| `box`, `sphere`, `cylinder` | World | `center`, then `size` (`[x, y, z]`), `radius`, or `radius` and `height` |
| `polygon` | both | 3 to 128 `points`, in XY on Canvas and XZ in World; World may set `yMin` and `yMax` together |

- `enabled` defaults to true, `role` to `solid` and `layers` to 1. `role` is `solid`, `trigger` or
  `containment`. `layers` is a 32-bit mask and cannot be zero. `tag` is one optional free-form label.
- Polygons may be concave. Self-intersection, degenerate edges and zero area are rejected. Without Y
  bounds, a World polygon is unbounded in local Y.
- `containment` needs a polygon, and its Node or any ancestor may not have authored pitch or roll.
- Shapes have no rotation of their own. Rotate the Node.
- A shape follows the full ancestor transform, including reflections. Scale that a shape cannot represent,
  such as unequal scale on a circle, fails the query with `spatial.invalid_collider_transform`, but only
  when its filters select that Collider.
- Colliders are authored data and are never saved. A Controller may override `enabled` and `layers`; see
  [Overlaps, overrides and spawned Colliders](#overlaps-overrides-and-spawned-colliders).

### Controller world transforms

`world_position()`, `world_rotation()`, `world_matrix()`, `local_to_world()`, `world_to_local()` and `look_at()`
on a Controller Node use the same logical transforms as raycasts: layers 1 to 8 above, with this callback's
earlier writes and without Reactive Drivers.

- World position is the transformed pivot. World rotation is the basis of `camera_world_pose()`, so it agrees
  with a Camera view under mirrored and unevenly scaled parents.
- Parents above the Controller's Node count, but Lua cannot reach them.
- `look_at()` writes a disposable rotation once, on World Stages only. Its target is a world point or a Node in
  the Controller's subtree, except the aiming Node and its children.
- World matrices are evaluated on first use in a callback and dropped after any transform write.

### Raycasts

`ctx:raycast(origin, direction, options)` covers the caller's whole mounted Stage, including mounted and
spawned Compositions, and never another mount. The implementation is
`engine/src/core/stage_collider_query.cpp` for the domain and `bind_stage_controller.cpp` for Lua.

- Disabled Colliders and the `layers`, `roles` and `exclude` filters are applied before any transform check.
- The nearest hit wins. Equal distances resolve in a stable order.
- Solids and triggers are filled: a ray that starts inside hits at distance 0 with the normal opposite to
  its direction. Containment is only its boundary, hit from either side.
- Canvas rays ignore Node depth.
- Queries read logical transforms: transforms, Collider overrides, spawns and destroyed Nodes from earlier in
  the same callback count, Reactive Drivers do not.
- A `ColliderIdentity` stands for one live Node occurrence and Collider ID. It stays comparable after the
  Node is destroyed and never matches a later one.

### Overlaps, overrides and spawned Colliders

`ctx:overlap_point()`, `overlap_sphere()` and `overlap_box()` share the raycast's mount, filters and identities.

- They default to solids and triggers and return every hit, nearest to the query's center first, then in Stage
  and Collider order. Touching counts. There are no contact callbacks; Lua keeps its own history.
- A hit's point is the Collider point closest to the query's center. Every role is filled, containment included,
  unlike a raycast.
- Tests are exact for tilted, scaled and mirrored shapes. A box is clipped to an extruded shape's span and
  projected along its axis, so no shape is approximated.
- `set_collider_enabled()` and `set_collider_layers()` write `StageControllerSample::colliders`, which merges per
  field like other disposable Controller channels. They reach only the Controller's own subtree and are
  independent of visibility. Shape, role and tag are fixed.
- `spawn_collider()` and Colliders in spawned Compositions use the ordinary transient Node budgets. A spawned
  World containment polygon follows the authored pitch and roll rule.
- `StageColliderQuery` keeps evaluated matrices across spawns and destruction. A transform write drops only the
  moved Node's subtree, and a filter write drops none.
- Overrides and spawned Colliders are never saved, and none of this implies `spatial-3d`. Rebuild a lasting
  change, such as an open door, from committed state.

### Movement

`ctx:move_and_slide(origin, delta, radius, options)` sweeps a circle through Canvas XY or World XZ against the
caller's mounted Stage. It shares the raycast's mount, `layers`, `exclude`, logical transforms and identities, and
never moves a Node. `collider_footprint()` turns a Collider into a planar footprint and
`engine/src/core/planar_movement.cpp` solves the movement in double precision.

- Solids obstruct and `containment` holds the mover inside. Triggers are ignored, and there is no `roles` option.
- Without selected containment, only solids count. Otherwise only polygons that admit the mover's whole span take
  part, with closed ends. If none does, or the mover starts outside them, the result is `invalid_start`. A mover
  without height that stands exactly between two stacked floors is admitted by both, so give it a `y_max`.
- `planar_union_boundary()` merges those polygons before the radius applies, so shared and partly shared edges are
  open, while holes, separate rooms and corner-only contacts stay closed. Each piece keeps its source Collider, and
  the sweep treats it as a wall. Flush walls report the first Collider in Stage order.
- Slits up to the seam tolerance (0.0001 m in World, 0.01 reference pixels on Canvas) are closed, plus the
  single-precision error of their position, at most one more tolerance. Isolated specks of outline up to four tolerances
  across are dropped, since slits leave them where several rooms meet. Wider gaps stay.
- World `y_min` and `y_max` are offsets from `origin.y` and default to 0. Spans that only touch do not obstruct, so
  a mover at floor height needs a `y_max` to meet walls that start at the floor.
- Spheres and upright capsules obstruct with their largest section inside the mover's span.
- A selected World box, capsule, cylinder or prism whose local Y is not vertical fails with
  `spatial.nonplanar_collider`, at any distance or height. Filters come first.
- Movers rest at twice the seam tolerance from a surface: 0.0002 m in World, 0.02 reference pixels on Canvas. A start
  may be up to one tolerance too deep, plus the single-precision error of its position; a deeper one returns
  `invalid_start` and stays put.
- A mover resting closer than one tolerance is eased back to the full distance, so rounding between calls does not
  add up. This step never crosses an outline or brings it closer to another solid.
- `max_slides` is 4 by default and 8 at most. An acute corner stops the mover.
- Work is counted in outline edges visited, never in time. Near the path, each containment edge visits every
  polygon it might touch. Passing `max_planar_work` (1,048,576) fails with `spatial.query_budget_exceeded`.

### Recovery

`ctx:nearest_valid_position(origin, radius, max_distance, options)` returns the valid start nearest to `origin`, or
`nil` when there is none in range. It selects Colliders and heights exactly as movement does, never moves a Node and
does not check for a path, so a result can lie behind a locked door.

- `max_distance` is required, positive and at most 1,000 m in World or 65,536 reference pixels on Canvas. Anything
  else returns `spatial.invalid_recovery`.
- A valid start comes back unchanged, even one closer than the resting separation. Any other result keeps the full
  separation.
- The nearest position lies nearest to the origin on one offset outline, or where two of them cross.
  `planar_nearest_valid_position()` takes outlines in order of distance and tests candidates nearest first.
  Movement's own start check has the last word, on the single-precision position the caller receives.
- Distances within a thousandth of the separation tie. The lowest X wins, then the lowest Y on Canvas or Z in World.
- The search widens in steps, so a generous `max_distance` costs little when a position is near.
- It shares movement's work limit, with crossings, candidates and polygon tests weighted by their measured cost.
  Exhaustion returns `spatial.query_budget_exceeded`, never the best position so far. Typical rooms use well under
  5% of the limit. Many overlapping polygons near the 128-vertex maximum can pass it, so keep collision outlines
  simpler than the artwork. Issue #1097 has the measurements; repeat them before changing the limit or a weight.

### Controller output queries

`ctx:viewport()`, `world_to_screen()`, `screen_to_ray()`, `screen_to_world()` and `pick_at()` read one output of
the caller's Stage. `engine/src/core/stage_output_view.cpp` has the projection,
`engine/src/host/stage_controller_outputs.cpp` connects the live backends and `bind_stage_controller.cpp` is Lua.

- Selectors are the viewport IDs and Render Surface names of `resolve_stage_output()`. Omitted means the first
  authored viewport, and a hidden one is an error rather than skipped.
- The Camera pose, lens and geometry are logical: layers 1 to 8, running eases and Motion Tracks, and this
  callback's writes, without Reactive Drivers. `StageTransitionBackend::logical_samples()` adds the running
  operations for every Controller read, including raycasts.
- While a Room navigation, Camera blend or Canvas emphasis runs, the view is the one on screen.
  `StageTransitionBackend::logical_view()` must follow the same order as `compose()`.
- `pick_at()` runs the [Picking](#picking) rules over that state with the rasters already admitted. A hit counts
  only when the selected output is the one that takes input at that point. A Layout that blocks gameplay input
  blocks it; individual elements of other Layouts do not. A Surface output hits only while an admitted,
  unobstructed display shows that exact pixel (`RuntimeUI::camera_feed_exposes()`), and it uses the same
  [Picking](#picking) rules as that display's pointer. Brief Sprite-only animation, such as a Gesture or a
  slide, does not move its regions here.

The Editor draws the Colliders of selected Nodes as edit-only
[wireframes](../editor/preview/STAGE_VIEWPORT.md).

## Drop Surface domain contract (#730)

A Drop Surface lets an Interactable be placed on a Stage.

- Canvas surfaces use local XY bounds with an optional polygon or coverage Image. A second, luminance
  Image can control scale, painter order and `zpos`.
- World surfaces are a plane, or named slot Nodes with optional jitter.
- The Stage does not name Rooms. A [Room claims surfaces](../engine/ROOM.md) in order.
- A drop samples a claim, or takes an explicit `uv` or `slot` target. Explicit targets use no random
  numbers, and a rejected drop does not advance the saved random state.
- A successful drop saves Location, mount key, position, rotation, scale, painter order, `zpos` and
  random state together. The object then has no link to the surface and does not follow it.
- A saved occurrence is `stage-root` or `room-placement`. Restore checks the mount and transform and
  never reads the mask.
- Masks must have valid dimensions and at least some coverage. A black depth map is valid. Mask
  content is part of the Save Contract.

Entry points: `RuntimeWorld::move_interactable`, the `move-instance` command with
`roomPresentation: drop`, and `noveltea.interactables.drop`.

## Feature Contract graph

`FeatureContractGraph::compile` builds one graph of Stages, Compositions, Assets, Animations,
Materials and Layouts. Everything that needs "what does this Stage use?" asks it:

| Question | Roots |
| --- | --- |
| Validation and package contents | every declared Stage and Composition |
| Assets that must be ready | mounted Stages |
| Prefetch | Stages of predicted Rooms |
| What must stay loaded | current, candidate and previous mounts |

`required_features()` gives the optional features a project needs, such as `spatial-3d`;
`missing_compiled_features()` compares them with the player build. A new reference must be added to
this graph, or it will be missing from packages. A Material text style input counts every allowed
style.

## Saved state

The save stores desired state per Node, in `stageNodes`, keyed by the durable key:

- a row has `owner`, `slot`, `address`, `transform`, `feature`, `motion` and `compositionInputs`, plus
  optional `cameraLens`, `light`, `audioSource`, `audioPlayback`, `compositing`, `deformation`, `simulationSurface`, `modelPlayback`, `modelMotionPhases` and
  `controlledPlayback`. At least one value must be set.
- `motion` and `modelMotionPhases` are nonempty objects keyed by
  [Ambient Motion Entry](../engine/MOTION_TRACK.md#live-realization-scene-cues-and-persistence) ID.
- `audioSource`, `compositing`, `deformation` and `simulationSurface` hold saved parameter overrides, keyed by the path inside the
  attachment, such as `{"mask.cutoff": 0.2, "emission.tint": [0.1, 0.2, 0.9]}` or `{"timeScale": 0.5}`. Empty objects, unknown paths and Nodes that cannot carry
  the parameter are rejected.
- `cameraLens` holds exactly one of `zoom`, `fovDeg` or `verticalSize`. It must match the projection of the
  Camera on that Node. A value equal to the authored one is kept, because it pins the lens.
- `audioPlayback` holds the discrete [Audio Source](../runtime/AUDIO_PLAYBACK.md#audio-sources) overrides,
  `playing` and `loopRange`. A cleared field is left out, and an empty object is rejected.
- After restore, a key missing from a mounted owner is dropped with a diagnostic. Keys of an owner
  that is not mounted are kept.
- Unknown keys and older row shapes are rejected.
- Optional fields are left out when unused, so projects without models or lights keep the same Save
  Contract.

Codec: `engine/src/core/save_state_codec/presentation_codec.cpp`.

## Camera feeds

An output with a `surface` target draws its camera into a named Render Surface instead of a viewport.
Nodes show it with `visualOutput` (in place of `visual`) or `mesh.output` (in place of a texture or
Material), or cut themselves out with `compositing.mask.output`.

- **Size:** the output chooses it, never the consumer: a fixed `width` and `height`, or a `scale` of the
  mount viewport above 0 and up to 2 (default 1), rounded up. Each axis is at most 8,192 pixels and the
  image at most 16,777,216. Relative sizes are checked again on resize.
- **Sharing:** every consumer samples the same completed image. `flipX`, `flipY` and a `sourceUv` crop
  belong to the consumer and use a top-left origin.
- **Source mount:** without `mount`, the output belongs to the consumer's own Stage mount. `mount` names a
  Stage Mount Slot of the same Room, Session or Scene, never a Stage. Surfaces inside a mounted
  Composition's private Nodes have no address.
- **Exclusions:** `exclude` lists Node addresses whose subtrees this output neither draws nor picks. Other
  outputs and saved visibility are unaffected. Viewport outputs have no exclusions.
- **Order:** producers run before their consumers, then viewports in authored order. The order is computed
  after exclusions, counts hidden Nodes and covers every mount in the snapshot. Missing or duplicate
  producers, self-feedback and longer cycles are errors (`spatial.surface_*`,
  `spatial.missing_surface_producer`, `spatial.duplicate_surface_producer`).
- **Reuse:** `StageSurfaceLeases` keeps an image for its mount occurrence, surface and size. A resize,
  camera cut, remount or changed source needs a new image before publication.
- **Input:** feeds are display-only unless the Surface target sets `forwardInput` and a custom screen Layout's
  feed port does too ([Forwarded input](../ui/LAYOUT_MOUNTS.md#forwarded-input)). A forwarding output collects
  Input Regions for its displays but never joins viewport picking. Canvas and World consumers stay
  display-only: a hit on their own Input Region is never passed on to the feed's camera.
- **Sound:** a feed never supplies the Stage's Audio Listener. See
  [Stereo position](../runtime/AUDIO_PLAYBACK.md#stereo-position) for `audioListener`, which must name a Node
  the Stage itself owns.

### Sibling mounts

`StageOccurrences` resolves `mount` for each presentation context, using the slot each Stage was declared in
(`StageMount::declared`). A continuous Stage therefore keeps its identity while its feed follows the Room
that mounts it. `StageSnapshot::surface_mounts` records the result, so each endpoint of a transition keeps
its own producers until the outgoing revision retires.

- `FeatureContractGraph` checks every Room, Room Archetype and the Session as a whole, so Project validation
  and export reject missing siblings and cycles between mounts. Scene and Lua mounts are checked when they
  are published. A rejected publication keeps the previous committed picture.
- A mount whose own viewports are hidden still produces surfaces that others show.
- Loading one Stage alone cannot resolve siblings. `StageSnapshot::missing_surfaces` lists them, and
  `missing_surface_diagnostics()` turns them into errors. Only editing previews may show such a snapshot:
  a missing feed draws a placeholder color, and content with a missing mask is replaced by a translucent
  one. See [Focused previews](../editor/preview/FOCUSED_PREVIEWS.md).

## Layout surfaces

A `layoutSurface` shows a Layout on a World Node with a plane Mesh that has no Material of its own.
Every panel authors integral positive `width` and `height` logical pixels (up to 8,192 per axis and
16,777,216 pixels total, subject to stricter device limits). It renders at one framebuffer texel per
logical pixel with UI scale fixed at `1`, respecting the Layout's `scalePolicy.text` (`inherit` or
`ignore`) independent of window size, DPI and player UI scale. One rectangular Input Region makes it
interactive and may cover part of the panel; without one it is display-only. The hit's UV maps into
the full Layout, clamped to valid edge pixels. Panel documents never take screen-space input. Capture
ends when the ray leaves the panel.

A new presentation revision mounts new panel documents, so a transition can keep showing the old ones. A
revision that changes only Model playback (or resizes the window without changing panel dimensions)
has nothing to keep apart: it shows the same document and image, and hover, clicks and document state
carry on.

## Reactive Drivers

`reactiveDrivers` is an ordered list of up to 64 visual filters on a Node: pointer parallax, spring,
smooth damp, noise and speech. Each drives `position`, `rotationDeg`, `scale`, `pivot`, or one float
Material parameter, on the gameplay or unscaled clock.

- Drivers change what is drawn, never input, gameplay or saves. A driver needing gameplay effect would
  have to be a different, reconstructible feature.
- They run after finite effects, on a copy. Offsets add up in authored order.
- Time steps are clamped to 100 ms. Non-finite and negative steps count as zero. A failed solver step
  resets to neutral.
- Noise is seeded from the durable Node key and the driver's index, so it is the same every run.
- State is dropped on unmount and on session replacement. Fixed-time previews skip drivers.
- The domain may use `twink::math` privately; no Twink type appears in the public state.

Code: `engine/src/core/reactive_driver.cpp`.

## Simulation Surfaces

A `simulationSurface` is a non-drawable singleton attachment on `canvas-2d` and `world-3d` Stage Nodes
(excluded from Composition mount roots). It runs a `simulation`-role Material into persistent MRT float
state (`1..4` attachments, `16..1024` per axis, `15..120` Hz fixed step, `1..8` `maxSubsteps`,
`uint32` `seed`, `0..240` `prewarmSteps`, and `gameplay` or `unscaled` `pausePolicy`). It adds no
`compiledFeatures` flag and never derives `spatial-3d` on pure 2D Canvas Stages.

- **Local and exported bindings:** `MaterialApplication` texture overrides on a Stage or Composition
  Node (including another `Simulation Surface`'s Material) may reference
  `{ simulationSurface: { node: "<localNodePath>", export?: "<publicSurfaceName>", attachment?: 0..3 }, filter?: "nearest" | "linear" }`:
  - Omitting `export` targets a local `Simulation Surface` on `node` within the same Stage or
    Composition instance; private paths into mounted Compositions are rejected.
  - Providing `export` targets a public surface declared in `CompositionContract.surfaces` on the
    local Composition mount at `node`. Each entry maps a public name to `{ node, export? }`: with
    `node` alone it names a local `Simulation Surface`; with `export` it re-exports a public surface
    from a local child Composition mount. Multi-hop re-exports alias the same terminal live
    occurrence with zero extra pool slot or simulation step, and derive `attachmentCount` from that
    terminal surface.
- **Occurrence isolation:** multiple mounted instances of the same Composition allocate independent
  persistent MRT slots keyed by live `StageOccurrenceId` (with `StageNodeKey` for durable
  addressing), guaranteeing zero cross-instance state bleed across renders, transitions and
  recomposition.
- **Acyclic simulation DAG:** `Simulation Surface` → `Simulation Surface` chaining (including across
  exported Composition surfaces) is validated for acyclicity at compile time and candidate
  admission; self-loops and cycles are rejected atomically. Pre-Stage stepping and `prewarmSteps`
  execute in topological order so every producer finishes all of its tick's substeps (or prewarm
  steps) first and downstream consumers always read the producer's final settled tick state. A
  paused (`pausePolicy`) or frozen (`timeScale == 0`) producer runs `0` substeps and holds its last
  published buffer while unscaled downstream consumers continue stepping and reading it.
- **Parameter control:** `simulationSurface.timeScale` (`[0, 4]`, default `1`) is a durable numeric
  Stage Parameter usable from authored values, Composition bindings, Motion Tracks, Scene, Lua,
  Reactive Drivers and Stage Controllers. `timeScale == 0` freezes stepping without clearing buffers.
- **Save Contract:** neutral fields are omitted from `sc2:` Save Contract hashing so unchanged Projects
  keep bit-identical hashes.
- **Six-axis lifecycle:** simulation buffers, step index, seed and fixed-step accumulator are
  disposable and commit atomically with the GPU frame. Passive Save leaves live buffers untouched.
  Load, Rollback, Semantic Skip and remount reset buffers to zero and execute deterministic
  `prewarmSteps` in bounded silent frames (`<= 64` views per frame). Static `sampleTimeMs` scrub and
  headless `noveltea render` reset to `seed` and execute exact `prewarmSteps`. Outgoing Room
  transitions freeze last-stepped buffers (`0` views) while continuous mounts keep stepping.
  Clock time respects `pausePolicy`, drops excess accumulator time beyond `maxSubsteps` and does not
  accumulate backlog while paused or frozen.
- **Capacity:** a frame holds at most 16 Simulation Surfaces and Particle Emitters together. Load and Room
  transitions hold the old and the new ones at once, so both must fit
  (`stage.simulation_pool_capacity`). A Room with more than eight cannot be loaded over itself.

Code: `engine/src/stage_simulation.cpp`.

## Particle Emitters

A `particleEmitter` is a drawable singleton attachment on `canvas-2d` and `world-3d` Stage Nodes. It
steps a `particle-process` Material into a persistent pool and draws one quad per slot with a
`particle-draw` Material. It adds no `compiledFeatures` flag and never derives `spatial-3d` on a 2D
Stage. The dependency closure includes both Materials, their textures and their masks.

| Field | Range | Default |
| --- | --- | --- |
| `processMaterial`, `drawMaterial` | Material applications with the matching role | required |
| `maxParticles` | `1..65536` | `1024` |
| `emitting`, `oneShot`, `localSpace` | boolean | `true`, `false`, `true` |
| `burstCount` | `1..maxParticles` | `maxParticles` |
| `rate` | `0..1000000` per second | `60` |
| `fixedFps`, `maxSubsteps`, `seed`, `prewarmSteps`, `pausePolicy` | as for a Simulation Surface | same |
| `pointerBrush` | requires `interactionBounds` | none |

- **Spawning:** a rate accumulator fills a window of consecutive slots that wraps modulo `maxParticles`,
  so new particles replace the oldest. An enabled `oneShot` emitter ignores `rate` and emits `burstCount`
  once when it is mounted or restored. A disabled emitter starts nothing but existing particles live on.
  An explicit burst works in either state and does not rearm `oneShot`.
- **Commit:** the spawn cursor, accumulator, tick, bursts and `oneShot` state commit with the particle
  buffers. A discarded frame repeats the same spawns.
- **Space:** `localSpace: true` moves live particles with the Node. With `false`, the emitter transform
  applies only at spawn. World-space velocities therefore ignore later Node motion.
- **Compositing:** Blend Mode and Visual Mask apply. A mask with artwork coordinates covers each quad.
  `emission` and `colorMatrix` are rejected unless the Node is flattened, because the draw Material owns
  color. Emitters cast no shadows.
- **Lifecycle:** pause, prewarm, Load, scrub and Room transitions follow the Simulation Surface rules
  above. An outgoing Room keeps drawing its frozen particles. Without a renderable float format the
  emitter draws nothing and the Stage still renders.

Code: `engine/include/noveltea/core/particle_spawner.hpp` and `engine/src/stage_simulation.cpp`.

### Local pointer and Spatial Impulses

Materials with role `engine-2d`, `engine-3d` or `simulation` may bind
`engine.local_pointer` as `(u, v, du, dv)` and `engine.local_pointer_state` as
`(hovered, pressed, dragged, valid)`. The topmost input-admitting viewport projects the
pointer onto undeformed local geometry. The supported bounds are Canvas Visual artwork,
bounded flattened Canvas groups and World Plane meshes. Missing bounds, a miss, Screen UI
or modal capture, static scrub and Deterministic Replay all yield zeros.

A Simulation Surface or a ReactiveSpring can opt into a `pointerBrush`. If the Node
has no supported bounds, supply `interactionBounds: {x, y, width, height}`. In World3D
these bounds lie on local XY at `z = 0`. A Simulation brush queues an impulse at the
hovered UV, with an optional `radius` in `(0, 1]` (default `0.08`) and `strength` in
`[-1, 1]` (default `0.05`). A spring brush scales local UV movement into a velocity kick: one
stroke across the whole Node adds `strength` channel units per second. That suits `scale` or `rotation`
but is invisible on a Canvas `position`, which counts pixels.
The interaction geometry is independent of Input Regions and their picking.

A Simulation Surface retains the first eight queued impulses until the next tick that
steps. Substep zero gets `u_impulsePos[8]` (`u, v, radius, strength`),
`u_impulseDir[8]` (`dirX, dirY, dirZ, flags`) and `u_impulseCount` (`count, 0, 0, 0`).
Consumption commits with frame publication. Gameplay pause and zero time scale discard
queued and incoming impulses.

A Particle Emitter brush feeds the same queue. Its impulses arrive in simulation space: the UV maps
onto `interactionBounds`, and radius and strength scale with the shorter side of those bounds.

The `inject-stage-impulse` Scene step uses the Stage owner and Node target shared by
other Stage cues. Its `impulse` is either `kind: simulation` with local UV, radius, strength
and optional direction components and flags, or `kind: spring` with `channel`, `velocity`
and optional one-based `driverIndex`. Without an index, all ReactiveSpring drivers on the
channel receive the kick. The cue is skipped during Semantic Skip. Impulse queues and
spring velocities are disposable and never serialized in Save File V1.
