# Stages, 3D World Lighting, Models, and Humanoid Avatars

Read this guide for Rooms, Stage ownership, coordinate conventions, attachment exclusivity,
World3D lighting/shadows, Materials, prepared Models, animation blending, and VRM 1.0/VRMA 1.0.
Exact shapes and rules live in:

- [`../reference/stage-attachments.md`](../reference/stage-attachments.md) — generated Stage Node attachment exclusivity, spaces, conflicts, and pairings
- [`../reference/materials.md`](../reference/materials.md) — generated Material roles, reserved uniforms/samplers, and built-in presets
- [`../reference/records/rooms.md`](../reference/records/rooms.md), [`../reference/records/stages.md`](../reference/records/stages.md), [`../reference/records/compositions.md`](../reference/records/compositions.md), [`../reference/records/motion-tracks.md`](../reference/records/motion-tracks.md)
- [`../examples/model-articulation.md`](../examples/model-articulation.md) — runnable Model + VRM gaze witness

## Rooms, Stages, and continuity

- **Rooms** own authoritative navigation (`Exits`), `Features`, lifecycle, `Reachability`, and an
  ordered `stages` stack. **Maps** project Room/Exit topology; they never create a second graph.
- **Stages** are either `canvas-2d` (Y-down logical units; camera position is pan offset from
  reference center `(W/2, H/2)`) or `world-3d` (right-handed Y-up meters; cameras look along `-Z`).
- Standalone Stages default to `room-local` (fresh occurrence per Room entry). `continuous` retains
  one live occurrence across Rooms that mount it (at most once per Room; leaving all mounting Rooms
  releases it). Gameplay state belongs in Properties/Locations, never in live Stage handles.
- Inline Stages default to `canvas-2d` and slot `default`. A Room may layer a `world-3d` Stage
  beneath a `canvas-2d` Stage.
- Room `slotClaims` link Node paths to exact Interactable Instances without changing `Location`.
  `dropSurface` claims commit a Stage-root transform and Location on drop; dropped instances do not
  follow subsequent surface motion.

## Addressing a Model from gameplay Lua

Use a Stage slot and a `StageNodeAddress`. Each path is a dense array of IDs. For example, if the
session owns slot `left` and the Model on node `prop` has a morph named `smile`, use

```lua
local address = {terminal = {"prop"}}
assert(noveltea.models.set_morph_weight("left", address, "smile", 0.5, {owner = "session"}))
```

For nested Compositions, add `composition_instances` in outermost-first order. See
[the Lua reference](../reference/lua-api.md) for `ModelCommand`, layer options, gaze targets,
and two-bone IK chains. These calls operate on a mounted Model. Stage Controllers use their own
[handle methods](../reference/stage-controller-api.md).

## Cameras, shots, and moving Nodes

Choosing a Camera and moving a Camera are different changes. A selection changes what one output shows. A
transform or lens change moves the Node, so every output that uses that Camera sees it.

- **Name outputs:** give a viewport an `id` to target it. A surface output is targeted by its surface name, and both
  share one namespace per Stage. Without `output`, a change targets the first authored viewport.
- **Three changes**, each a Scene step, a Dialogue cue and a Lua call:
  - `set-stage-camera` selects a public Camera Node with `camera`, or removes the choice with `clear: true`.
  - `set-stage-transform` uses `resetAll`, `clear` and `set` (`position`, `rotationDeg` or `lookAt`, `scale`, `lens`).
    Put the lens of a Camera in the same `set` when both must move together.
  - `set-camera-lens` sets the one value of the projection: `zoom` (Canvas), `fovDeg` (perspective) or `verticalSize`
    (orthographic).
- **Selection owner:** `selectionOwner` is `invocation` (default, ends with the Scene or Dialogue), `active-room`,
  `continuous` or `runtime-session`. The innermost owner wins. Transforms and lenses belong to the mounted Stage and
  outlive the Scene that set them.
- **Timing:** instant by default. `durationMs`, `easing`, `clock`, `skippable` and `await` ease the picture. The final
  value is saved at the start, so Load and Rollback never resume halfway. A new change starts from the picture on
  screen. Perspective and orthographic Cameras cut to each other instead of blending.
- **`lookAt`** aims local -Z once on a World3D Stage, at `worldPoint` or at a public `node` with an optional local `offset`.
  It does not follow later movement. Use a Stage Controller for tracking.
- **Ambient tracks:** a replacing ambient Motion Track takes the picture back when an easing on its channel ends. Disable that
  entry first, or animate another Node.
- A continuous Stage mounted with `camera: inherit` keeps the framing of the last Room. Writing the Camera's `position`
  ends that.

```yaml
- id: blend-witness
  type: set-stage-camera
  owner: active-room
  target: { slotId: court }
  camera: { compositionInstances: [], terminal: [witness-camera] }
  durationMs: 1500
  easing: ease-in-out
  await: true
```

## Stage Node attachment exclusivity

- Do **not** memorize attachment conflicts—check
  [`../reference/stage-attachments.md`](../reference/stage-attachments.md).
- Primary drawables (`visual` including `visualColor`/`materialApplication` quads, `mesh`, `model`,
  and `text`) are **mutually exclusive** (at most one per Stage Node).
- Intentional pairings preserved by the registry:
  - `layoutSurface` (`world-3d`) requires one un-materialed `plane` `mesh` and allows at most one
    rectangular `inputRegion` on the same Node.
  - `canvasLayout` (`canvas-2d`) works standalone or overlaid on a `visual` Node.
- To show a camera feed on a Node, give the Stage an output with
  `target: {kind: surface, surface: <id>}` and set `visualOutput: {surface: <id>}` (instead of
  `visual`) or `mesh.output` (instead of a texture or Material). List the showing Node in the
  target's `exclude`, or the feed is rejected as feedback. These feeds are display-only.
  Only a custom screen Layout's `<nt-camera-feed>` can forward input: set `forwardInput: true` on both the
  Surface target and the Layout's `contract.feeds` port.
  Add `mount: <slotId>` to show the output of another Stage mounted in the same Room, Session or
  Scene. Every Room that mounts the showing Stage must then provide that slot and output.
- `audioSource` gives a Node its own sound, beside any drawable, and `audioListener` on the Stage chooses who hears it.
  See [`audio-and-video.md`](audio-and-video.md).
- `composition` mounts are containers: no primary drawable, `camera`, `light`, `layoutSurface`, or
  `canvasLayout` on the mounting Node.
- `colliders` lists named query shapes for Stage Controller raycasts, overlaps and movement. Canvas takes `rectangle`, `circle`,
  `capsule` and `polygon`; World takes `box`, `sphere`, `capsule`, `cylinder` and `polygon`. Polygon points
  are XY on Canvas and XZ in World. Use `layers` and `role` (`solid`, `trigger`, `containment`) to filter.
  Shapes cannot rotate on their own, so rotate the Node. See
  [`technical/STAGE_CONTROLLERS.md`](../technical/STAGE_CONTROLLERS.md#raycasts).
- Composable non-drawables (`inputRegions`, `colliders`, `dropSurface`, `light`, `camera`, `controller`,
  `reactiveDrivers`, `motion`, `flatten`) combine per the registry's space/cardinality rules.
- `motion` lists up to 8 ambient loops, each with its own `id`, `track` and optional `playbackRate` and
  `enabled`. Name an inline track of the same Stage or Composition with `track: { kind: inline, id }`, or
  a catalog Motion Track with `track: { kind: record, track }`. Bind `motion.<id>.track`, `.enabled` or
  `.playbackRate`. Only one enabled replace track may write a channel, so make the others
  `blend: additive` or start them disabled. In a Scene, `stage-motion` with `mode: ambient` and
  `action: set` needs `entry`. `disable` and `clear` without `entry` affect every entry.
- For a one-off animation, use an inline track, not a catalog record. Add the track to `motionTracks` of
  the Stage or Composition that owns the Node, set `loop: loop`, target the Node by its path from the
  root, put a key at 0 with the field's current value, and add a `motion` entry on the Node that names
  the track. In the Editor, **Animate** in a field's source menu does all of this in one step, with
  Keyframes, Pulse, Flicker and Sway as starting shapes. Create a catalog Motion Track only when
  several Nodes or Stages share the motion. There, `self` and child paths start at the playing Node.
- Animate a `number`, `vec2`, `vec3` or `color` input of a Composition from outside with a Motion Track
  whose `target` is the mount Node: `property: compositionInput` and `parameter: <input name>`. Color
  keys are `{ r, g, b, a }`. A Composition cannot animate its own inputs, and an input that reaches a
  `motion.<id>.playbackRate` binding cannot be animated.
- Inside a Composition, a Node reads an input through `bindings`, whose keys are field paths such as `visual.tint`. To
  give each field its own range, use a Response Mapping instead of the plain input name:
  `deformation.sway.amplitude: { input: wind, from: [0, 1], to: [2, 14] }`. The input must be `number` or `integer`,
  `from` must rise, and `to` may fall. `to` takes numbers, vectors or colors, to match the
  field. An optional `curve` of `{ t, value, mode }` stops shapes the response. `inputs.<name>` maps a value into a
  nested Composition. Discrete and resource fields accept only the plain input name.
- `compositing: { blendMode: normal | add | screen | multiply }` combines a Visual, Mesh or flattened
  Canvas group with the backdrop without changing its Material. Artistic modes on a Mesh need
  `transparent: true` or a Material with `alphaMode: blend`. On a `flatten` Node it targets the
  finished group. Blend Stage Text by flattening it.
- `compositing.colorMatrix` (same targets) is 20 numbers: rows R, G, B, A over `(r, g, b, a, 1)`.
  It cannot grade a Material with a custom fragment shader; put that Node in a `flatten` parent and
  grade the parent.
- `compositing.emission: {tint: "#ffffff", strength: 2, mask: {image: sign, channel: r}}` adds
  light to graded art on HDR outputs. Use a Visual, a Mesh without a Material, or a flattened
  Canvas parent for text or custom-shaded children. An empty block defaults to white and strength 1.
  Strength accepts 0–64. The optional image follows the artwork and supplies a numeric channel
  (`r` by default, also `g`, `b`, `a`). Omit the mask for full strength. Black stays black and alpha
  stays unchanged. Screen and Multiply limit highlights.
- `compositing.mask: {image: mask-asset, channel: r}` (same targets) hides artwork with one image
  channel (`a` by default). Optional: `coordinates: artwork|local`, `offset`, `scale`, `rotation`,
  `invert`, and `coverage: threshold` with `cutoff` and `feather`. `invert: true` with an offset and a
  small scale cuts a hole. Like `colorMatrix`, it cannot target a custom fragment shader. A Mesh needs
  `transparent: true` or `alphaMode: blend`; `local` on a `flatten` Node needs `flattenBounds`.
  `output: {surface: <id>, mount: <slotId>}` instead of `image` masks with a live camera feed. Its
  colors are premultiplied, so half-transparent white reads 0.5 through `r`.
- `compositing.blurRadius` (0–64) blurs a finished `flatten` group, at most four per output. Color matrix
  applies before it and mask after it, so a mask keeps a blurred reflection inside its shape. To blur
  one Visual, put it in a `flatten` parent. Groups flatten at most four levels deep.
- `compositing.clip: {x, y, width, height}` (`canvas-2d`) cuts the Node's descendants, not the Node or
  its Input Regions. It works on an empty container. If the clip can rotate, also set
  `flatten: true` and `flattenBounds`, or validation at load fails.
- `flattenBounds` gives a `flatten` group a fixed local rectangle, so its image does not depend on the
  camera. Content outside it is cut off.
- `gridMesh: {columns, rows}` subdivides one drawable without changing its look. Use a Canvas or
  World Visual, a `flatten` result (which wins when the Node has both), or a `world-3d` `plane` `mesh`.
  Each axis takes 1–255 cells with `(columns + 1) × (rows + 1) ≤ 65535`, so 255 × 255 is invalid.
  Start at 4 × 4 or 8 × 8. Picking still uses the flat shape.
- `deformation: {kind: sway, amplitude: 12}` swings the `gridMesh` drawable without changing its
  Material. For a World Visual or plane Mesh, `amplitude` is in metres (try `0.1`),
  y points up and shadows follow. `gridMesh` is required, and so is `flattenBounds` on a `flatten` Node. Optional:
  `direction`, `frequency` (swings per second), `phase` (degrees), `tilt` (degrees toward +Z in World3D),
  `anchor` (resting point,
  `[0.5, 0]` is the top center), `clock: gameplay|unscaled`, and
  `influence: {image: weight-asset, channel: r}`, where black stays still and white moves fully.
  Custom fragment shaders work; custom vertex shaders do not.
- `deformation: {kind: weightedTransform, influence: {image: weight-asset}, r: {...}, g: {...}}` moves up to
  four parts of one drawing on their own. The image's red, green, blue and alpha are the weights of slots
  `r`, `g`, `b` and `a`. Each slot takes `pivot` (`[0.5, 0.5]` is the center), `translation`, `scale`
  (negative mirrors) and `rotation` in degrees. Omit unused slots. Weights below a sum of one leave the
  rest in place, and larger sums are normalized. It takes no `clock` or `channel`.
- Other `deformation` kinds, one per Node. Lengths are pixels on Canvas and metres in World3D. The first
  three take the same optional `influence` as sway.
  - `bend`: `axis` (along the stem), `pivot`, `angle` (degrees at the far end), `falloff`, `tilt`.
  - `wave`: `direction` (of travel), `amplitude`, `wavelength`, `speed` (length per second), `phase`,
    `tilt`, `clock`. For a flag in World3D try `amplitude: 0.1, wavelength: 1, speed: 0.5, tilt: 90`.
  - `expand`: `pivot`, `scale`, `strength` from 0 to 1. Animate `strength` for breathing.
  - `displacementMap`: requires `influence: {image}`. Each color moves by 2 × value − 1: `amplitude` for x
    and y, `depth` toward the front. Optional `channels: [r, g, b]`, `alphaInfluence`, `uvOffset`,
    `uvScale`, `uvRotation`.
  - `interactiveRipple`: one stateless radial ripple with `centerMode` (`parameter` or `pointer`), `center`,
    `radius`, `amplitude`, `wavelength`, `speed`, `phase`, `clock`, and optional `influence`. In `pointer`
    mode the topmost eligible input-admitting viewport resolves one local point per occurrence and shares it
    across cameras, live feeds, shadows and outlines.
  - `tilt: 90` moves toward the front instead of within the plane, so use it in World3D only.
- Blur radius, mask `offset|scale|rotation|cutoff|feather`, `audioSource.gain`, `audioSource.pitch` and every deformation number can change at run time.
  Name them by path, such as `compositing.blurRadius`, `compositing.mask.cutoff`,
  `deformation.sway.amplitude`, or `deformation.weightedTransform.r.rotation`: as a Composition binding target, in a Motion Track
  (`property: stageParameter, parameter: <path>`, or `type: oscillate, kind: parameter`), in a Reactive Driver
  (`target: stageParameter, parameter: <path>`), in a `set-stage-parameters` Scene step, with
  `noveltea.stages.set_parameters(stage, node, patch)`, or in a Stage Controller (`node:parameter(path)`,
  disposable `node:set_parameters(patch)`, and durable Ambient `node:commit_parameters(patch)`). The
  Node must already have the mask, `emission`, `audioSource`, deformation kind, slot or `flatten`. An animated blur counts toward the four blurred
  groups even at radius 0.

- `compositing.emission.strength` is a number that every writer above can change. `compositing.emission.tint`
  is an opaque color. Bind it to a `color` input. In a Scene step or Motion Track keyframe write sRGB
  components from 0 to 1, `[0.1, 0.2, 0.9]`. In Lua, including Stage Controllers, write `{r=0.1, g=0.2, b=0.9}`.
  Tint tracks blend in linear light and need `blend: replace`. Reactive Drivers and `oscillate` cannot write
  tint; use them on strength. Declare `emission: {strength: 0}` for a light that starts off.

## HDR outputs, bloom, and output postprocessing

These belong to one entry of a Stage's `outputs`, not to the Stage or a Material:

```yaml
outputs:
  - camera: { compositionInstances: [], terminal: [camera] }
    target: { kind: viewport }
    colorPipeline: hdr
    bloom: {}
    postprocess:
      - { material: warm-tint, parameters: {}, textures: {} }
```

- `colorPipeline: hdr` (default `sdr`) draws that output in linear light, then applies bloom, the
  Stage `toneMapping` and sRGB once to the whole picture, unlit art and in-world Layouts included.
  Keep color-critical art, such as portraits, on a separate SDR output. Screen UI is never affected.
- `compositing.emission` and `bloom` need HDR. `bloom` on an SDR output is rejected. Its fields are
  `threshold`, `softKnee`, `intensity` and `scatter`; `{}` uses the defaults.
- `postprocess` runs up to 4 `postprocess`-role Materials in order, on SDR or HDR outputs, after tone
  mapping. Parameters take literals, Property bindings and standard facets. `clock: unscaled` keeps a
  pass's `occurrence-time` running while the game is paused. This chain is authored and never saved,
  unlike the saved World and Screen Postprocess Effects.
- Custom scene fragments on an HDR output need `shaderOutput: sdr-and-linear-hdr` (see
  [`../technical/SHADERS.md`](../technical/SHADERS.md)).
- A device without HDR support draws the output as SDR, without bloom or `compositing.emission`.
  Engine3D emission and the `postprocess` chain stay. Check that the art still reads that way.
- Too many large HDR outputs fail at render time with `stage.effect_memory_capacity`; `validate`
  alone does not catch it. Run `noveltea render room <id>`.

## Simulations, particles, and impulses

```yaml
- id: pond
  bounds: { x: 0, 'y': 0, width: 240, height: 240 }
  visualColor: '#ffffff'
  materialApplication:
    material: pond-view
    parameters: {}
    textures: { s_field: { simulationSurface: { node: pond }, filter: nearest } }
  simulationSurface:
    material: { material: pond-water, parameters: {}, textures: {} }
    resolution: { width: 128, height: 128 }
    prewarmSteps: 60
    pointerBrush: { radius: 0.1, strength: 0.5 }
- id: rain
  transform: { position: [400, 0, 0] }
  particleEmitter:
    processMaterial: { material: rain-process, parameters: {}, textures: {} }
    drawMaterial: { material: rain-draw, parameters: {}, textures: {} }
    maxParticles: 512
    rate: 80
```

- A `simulationSurface` steps a `simulation` Material into float state and draws nothing by itself.
  Show it by binding it to a texture slot, as above. Another field can read it too, but never in a cycle.
  One `filter: linear` reader makes the field half-float. Use `nearest` for exact state.
- Each mounted Composition owns its own field. Publish one with the Composition Contract's `surfaces` and
  bind it with `{node: <mount>, export: <name>}`. Private node paths into a mount are rejected.
- A `particleEmitter` steps a `particle-process` Material and draws each particle with a `particle-draw`
  Material. `oneShot: true` emits `burstCount` once at mount instead of following `rate`.
- `simulationSurface.timeScale`, `particleEmitter.emitting`, `particleEmitter.rateScale` and
  `particleEmitter.speedScale` can change at run time. They are saved; fields, particles, impulses and
  spring motion are not. Save leaves them running. Load, Rollback, Semantic Skip and a remount start
  again from `prewarmSteps`, which is also the only state that `noveltea render` shows.
- `pointerBrush` lets the pointer push a field, an emitter or a `ReactiveSpring`. The topmost Stage that
  admits input gets the pointer, so give an overlay Stage `target: {kind: viewport, admitsInput: false}`.
  An emitter always needs `interactionBounds`. A spring brush moves too little for a Canvas `position` in
  pixels; use it on `scale` or `rotation`.
- One frame holds 16 fields and emitters together and 64 steps. Load and Room transitions hold both Rooms,
  so keep a Room at eight or fewer. More fails at render time with `stage.simulation_pool_capacity` or
  `stage.simulation_view_capacity`; `validate` alone does not catch it.
- A device without float targets draws empty fields and no particles. Keep the story readable without them.

## Visuals, Input Regions, and picking

- Canvas draws sort by plane (`background`, `content`, `overlay`) then `painterOrder`. Bounds are
  local to the Node; avoid double-offsetting `position` and `bounds`.
- Aspect-preserving `sourceUv` uses top-left normalized UVs. Regions outside a crop clip rather than
  stretch.
- `InputRegion`s define hit geometry only; Room `regionBindings` supply semantic targets. Inert
  `none` targets are valid. Indexed mask images require Nearest sampling (red 1–255 = hit).
- Visual Nodes may reference **Video Assets** directly (always silent; see
  [`audio-and-video.md`](audio-and-video.md)).

### Attaching Nodes to a Model

Add `modelSocket` to a World Node whose immediate parent has a `model`, or anchors a Stage Cast entry
(in which case pass `cast: <cast-entry-id>`). The Node and all its children then follow that part of the
Model, so one empty Node can carry a mesh, a light and an Input Region together:

```yaml
- id: holder
  model: { asset: hero }
  children:
    - id: lantern
      modelSocket: { bone: rightHand } # or {binding: grip}, a kind: node key in the Asset's modelBindings
      # add cast: <entryId> when following a Stage Cast Character anchored on holder
      transform: { position: [0, -0.1, 0] } # offset inside the joint's frame
      children:
        - {
            id: glass,
            mesh: { primitive: box },
            inputRegion: { shape: box, minimum: [-0.5, -0.5, -0.5], maximum: [0.5, 0.5, 0.5] },
          }
        - { id: glow, light: { kind: point } }
```

- The attachment follows clips, overrides, Motion Tracks, IK and gaze. It ignores uncommitted Controller
  bone changes, smoothing and springs, so its hit area still matches after Load.
- It cannot follow a spring joint. Ambient-clock clips and unscaled Motion Tracks cannot move the joint or
  its parents.
- No gaze, IK or `lookAt` may target the attached subtree. At most eight sockets can be nested.

## World3D lighting, Materials, and shadows

- `light` attachments exist only on `world-3d` Stages/Compositions (max 1 per Node, deriving
  position and `-Z` direction from world transform). Lighting is **strictly Stage-scoped** (Stage A
  never lights Stage B).
- Four kinds: `hemisphere` (linearly summed CPU fill pair), `directional`, `point`, and `spot`
  (glTF `KHR_lights_punctual` attenuation/cone falloff).
- Per-Stage caps: **8 direct lights** (`directional`, `point`, `spot`) and **1 `directional` + 2
  `spot` shadow casters** (max 3 total; overflow ranks deterministically by `(castShadows desc,
directional first, authored tree order)` and demotes excess casters rather than failing).
- Unlit surfaces (`engine-3d-unlit`, `Visual`, `Text`, `LayoutSurface`) bypass lights, and on SDR
  outputs also tone mapping. Lit surfaces with zero active lights render emissive-only.
- Stage `toneMapping` (`aces | reinhard | none`) defaults to `aces` on `world-3d` and `none` on
  `canvas-2d`. A Canvas accepts a curve only when one of its outputs uses HDR.
- `Engine3D` Materials support `engine-3d-unlit`, `engine-3d-pbr`, `engine-3d-toon`, `engine-3d-mtoon`,
  and custom `.sc` overrides. `alphaMode` (`opaque | mask | blend`, `alphaCutoff`) and `doubleSided`
  are `Engine3D`-only. Per-slot Model overrides use unified `MaterialApplication`. Custom scene
  fragments (`engine-2d`, `engine-3d`) default to `shaderOutput: sdr`; dual-mode linear HDR requires
  `shaderOutput: sdr-and-linear-hdr` and reflected `u_outputPipeline`.
- Check [`../reference/materials.md`](../reference/materials.md) for parameter defaults, sampler
  stages, and reserved inputs (and [`../technical/SHADERS.md`](../technical/SHADERS.md) for shader
  invariants). Shadow passes allocate zero GPU targets when shadows are unused; custom vertex-stage
  shadow casters are rejected at validation.

## Prepared Models, skinning, morphing, and layered blending

- Models are prepared on the host (`noveltea asset inspect <id>`, `noveltea stage import-gltf`)
  with verified Ozz clip fidelity and unified 7-attribute geometry (`Model Asset` under `assets`).
- GPU skinning supports up to **256 joints/skin**, **64 skins/asset**, and **4 influences/vertex**
  via vertex texture `s_skinMatrices` (sampler stage `15`, mutually exclusive with `s_deformWeights`
  on deformed World planes). Sparse CPU morphing supports up to **256
  morph targets/mesh** (`morph` bindings fan out across matching mesh nodes by target name or
  revision-pinned `(mesh/node, ordinal)`).
- `nodeVisibility` hides meshes on a node subtree while preserving joint matrix evaluation.
- Animation blending uses **8 layers (`0..7`)** per `(ModelNode, T|R|S)` and morph target:
  - Layer `0` supports disjoint-channel concurrency; layers `1..7` hold at most 1 active clip + 1
    `Disposable` outgoing crossfade clip (`override` or `additive`, weight `[0, 1]`, optional subtree
    `mask`).
  - Pose composition stages: (1) rest → (2) clip layers `0..7` → (3) authored/desired overrides,
    `morphWeights`, `nodeVisibility` → (4) seekable `Motion Track`s → (4.5) authoritative IK, gaze,
    and node constraints → (5) **visual-only `Disposable`** (`Stage Controller` overrides, pointer
    gaze, smoothing, VRM expression arbitration, blink/speech, SpringBones).
- Gameplay `InputRegion.model_node` tracks **Stages 1–4.5 only**—never Stage 5 disposable state or
  dangling SpringBone descendants (`blocked_tracking_nodes`).
- Morph-only clips require only `model-3d`; Ozz TRS clips or bounded Ozz IK derive `model-3d-ozz`.

## Humanoid VRM 1.0, VRMA 1.0, and MToon

- Both `.vrm` avatars and standalone animation-only `.vrma` libraries are `AssetKind::Model`
  (mounting a `.vrma` as a renderable `Model` fails with `model.animation_only_asset`).
- Strictly **VRM 1.0 / VRMA 1.0** (`VRMC_vrm`, `VRMC_vrm_animation`, `VRMC_materials_mtoon`,
  `VRMC_springBone` + `_extended_collider`, `VRMC_node_constraint`). **Legacy VRM 0.x is rejected**
  (`model.unsupported_vrm_version`). `firstPerson` is ignored with a diagnostic.
- `VRMC_materials_mtoon` maps to `engine-3d-mtoon` (taking precedence over co-authored
  `KHR_materials_unlit`), supporting shade/matcap/rim/UV-anim/outlines (`worldCoordinates` or
  `screenCoordinates`) and 4 deterministic draw tiers (`OPAQUE`, `MASK`, `BLEND`+`transparentWithZWrite`,
  `BLEND`).
- External `.vrma` clips (`clipAsset`) retarget at runtime across compatible VRM 1.0 rigs.
  Expression arbitration handles `block` (`> 0` zeroes target) and additive `blend` across
  `morphTargetBinds`, `materialColorBinds`, and `textureTransformBinds`; `isBinary` rounds after
  attenuation.
- Bounded IK provides up to **4 two-bone chains** plus anatomical `chest → neck → head` aim,
  composed with `lookAt` (`bone` or `expression` `RangeMap`s). Both VRM avatars and non-VRM `.glb`
  models share the same gaze/IK schema.
- Gaze intents take optional `headWeight` (default `1`), `neckWeight` and `chestWeight` (default `0.35`) in `[0, 1]`,
  and an eye-only `eyeOffsetDeg: {yaw, pitch}` in `[-60, 60]` degrees for glances. Lua uses `head_weight` and so on.
- Model `blink` accepts `blinkOnGazeShift`, `gazeShiftThresholdDeg` (default `20`) and `gazeShiftCooldownMs`
  (default `400`).
- A Profile's `expressionSmoothing` is `smooth-damp` over `120` ms by default, or `mode: spring`. An Expression's
  `fadeMs` overrides it: omit it to inherit, or set `0` to cut.
- SpringBones run fixed-step Verlet (`120 Hz`, max `6` substeps/frame), reset to current upstream
  pose on Load, Rollback, Skip, remount, teleport (`> 2.0 m`), static scrub, and `noveltea render`.
  Hard admission caps per Asset: `64` springs, `256` joints, `128` colliders, `64` groups, `4,096`
  joint×collider pairs, `256` constraints.
- Reachable VRM/VRMA/`engine-3d-mtoon`/IK features derive `compiledFeatures: model-3d-vrm`.
  Use `noveltea render model|character|stage` with `--vrma`, `--gaze-target`, and `--target-node`
  to inspect static output.
