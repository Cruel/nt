# Models

How a glTF or VRM file becomes a moving model on a Stage, and the rules that keep picking, saves and
drawing in agreement. For authoring fields, see [Asset](../engine/ASSET.md). For
Characters, see [Character](../engine/CHARACTER.md).

Decisions: [ADR 0013](../adr/0013-prepared-models-and-animation-evaluators.md) (preparation and Ozz),
[ADR 0015](../adr/0015-world3d-lighting-materials-and-shadows.md) (lighting),
[ADR 0016](../adr/0016-skinned-morphed-models-and-3d-characters.md) (skins, morphs, Characters),
[ADR 0017](../adr/0017-humanoid-characters-vrm-vrma-mtoon.md) (VRM, IK, springs),
[ADR 0029](../adr/0029-stylized-viseme-lip-sync-mouth-arbitration-and-expressive-avatar-control.md) (viseme lip-sync, mouth arbitration, avatar polish).

## From file to screen

1. **Prepare, on the author's machine.** `tools/project_authoring/model_preparation.cpp` parses the
   file with cgltf and checks it. `model_ozz_conversion.cpp` there converts clips to Ozz. Players and the
   editor's WebAssembly never include either.
2. **Load.** `engine/src/core/prepared_model_codec.cpp` reads the Prepared Model.
3. **Play.** `engine/src/core/model_playback.cpp` tracks clips and layers. `model_ozz_evaluator.cpp` and
   `model_ik_evaluator.cpp` there sample clips and solve IK.
4. **Pose.** `evaluate_sampled_model_pose()` in `engine/src/core/spatial_stage.cpp` combines the layers.
   VRM code is in `engine/src/vrm/`.
5. **Draw.** `engine/src/stage_world_realizer.cpp` builds draw commands. `RenderHost` prepares joint
   textures and morph buffers.

## Files and preparation

- A `.glb` must be self-contained. A `.gltf` may use local files inside the project, never remote or
  escaping paths.
- Model Assets have no locale variants. To localize a texture, bind the slot to an Image Asset.
- Only VRM 1.0 and VRMA 1.0 are supported. VRM 0.x is rejected.
- To inspect an avatar's movement with a fixed camera and compare its drawn pose with Blender,
  see [Compare a capture in Blender](../editor/CLI_RENDERING.md#compare-a-capture-in-blender).
- An unknown extension is an error when the file requires it, and a warning when it only uses it.
- A file may contain several glTF scenes. A missing or ambiguous choice is reported where the model is
  placed, not on import.
- Bindings give nodes, clips and materials a stable key. A binding that relies on order pins
  `sourceRevision` and becomes stale when the file changes. Never silently choose another target.
- Size limits are in `model_limits` in `engine/include/noveltea/core/prepared_model.hpp`.
- Every converted clip is compared with glTF interpolation, and preparation fails if it drifts too far.
- Loaders reject malformed counts, offsets and versions, and truncated data, before allocating or
  calling Ozz. A matching hash is not proof that the data is valid.
- Morph weights belong to a Node and a target, not to the mesh. Two Nodes that share a mesh keep their own
  defaults, bindings and animation.
- The morph target limit is per mesh. The sparse delta limit is per Model. A mesh without targets does no
  morph work when posed.
- `mouth_mask` holds one byte per vertex on morphed primitives that mouth motion reaches, and is empty
  elsewhere. `tools/project_authoring/model_mouth_mask.cpp` derives it from the VRM vowel expressions and
  from recognized mouth, jaw, tongue and viseme names. Vertices moved strongly by a blink stay at 0, so a
  whole-face expression can give up the mouth and keep the eyes. Coincident vertices share a value, so
  seams stay closed.
- Preparation keeps the exact list of channels each clip writes. Without it, the rest values Ozz fills
  in would erase other motion.
- Images read on the CPU, such as Input Region masks, keep their exact dimensions and readable pixels.
  Do not send them through lossy block compression.

"Prepared Model" is a versioned format: a layout change follows the
[schema version policy](../architecture/SCHEMA_VERSION_POLICY.md).

## Placement

- One Model per Node, instead of another drawable. It may share the Node with an Input Region, Drop
  Surface or Stage Controller.
- `rootTransformMode: stage-owned` moves one root's rest transform onto the Node. That root is then
  locked: clips, overrides and tracks may not target it. The default is `model-owned`.
- `excludedClips` applies everywhere: starting clips, Scene steps, Lua, Controllers and editor preview.
- Texture priority: occurrence override, Asset binding, file texture. Wrap mode always comes from the
  file. Filtering comes from the Image Asset if one is bound. Color space comes from the slot.
- Model geometry never blocks gameplay picking and is never a hit area by itself.

## Pose layers

Each node channel is computed in this order:

1. Rest pose
2. Clips, in layers 0 to 7
3. Authored and desired overrides
4. Motion Tracks, replace then additive
5. IK, then gaze, then VRM constraints
6. Disposable layer: Controller changes, pointer gaze, smoothing, speech, blinking, Controller morph
   weights, then springs

Steps 1 to 5 are the **authoritative pose**. Step 6 is only drawn. If step 6 moves a constraint
source, the affected constraints are recomputed for drawing only.

- Several clips can play in layer 0 if they write different channels. Higher layers hold one clip each.
  An overlap without explicit replacement is an error.
- A finished clip keeps its last pose until replaced or stopped.
- Crossfades are visual. Saves, picking, Skip and previews use the settled target.
  Interrupting one captures the blended pose as the new starting point. Never chain old fades.
- IK and gaze targets are read before any model is solved, so two models can look at each other in any
  order.
- Gaze intents support optional sparse `headWeight` (`1.0`), `neckWeight` (`0.35`), and
  `chestWeight` (`0.35`) in `[0, 1]` (zero weights yield eye-only tracking) plus additive
  `eyeOffsetDeg` (`{ yaw, pitch }` clamped to `[-60, 60]` degrees inside `vrm::evaluate_look_at()`
  before VRM `RangeMap` limits). With `target: none`, `eyeOffsetDeg` composes additively over
  active VRMA `lookAt` or neutral.
- Gaze and IK smoothing uses hemisphere-aligned 4D Twink `SmoothDamp` with unit-sphere
  renormalization and tangent velocity projection so 180° flips take the shortest path without
  wrap-around spin or norm drift. All expression and gaze/IK Twink velocity state is strictly
  disposable outside `SessionState` and Save V1: passive Save leaves live velocity untouched, while
  Load, Rollback, Semantic Skip, and static scrub settle immediately with zero residual velocity.
- Keep separate writable surfaces per transition revision, so both ends of a transition can hold
  different poses.

## Picking

A region with `modelNode` follows the authoritative pose, never the disposable layer. Otherwise a hit
could work before saving and miss after loading.

- A tracked node, or any ancestor, cannot be written by an ambient-clock clip or an unscaled track.
- Spring joints and their descendants cannot be tracked.
- To move a tracked node for gameplay, a Controller must commit the change instead of drawing it.
- Never merge the authoritative and visual poses.
- A [Model Socket](../architecture/SPATIAL_STAGE_CONTRACTS.md#model-sockets) tracks its Model Node in the
  same way. `ModelPlaybackCatalog::socket_nodes` lists the Nodes that child sockets follow.

The editor's own mesh picking is separate, in `apps/editor_preview/viewport_edit_overlay.cpp`, and is
never used by gameplay.

## Springs

`engine/src/vrm/spring_bones.cpp` runs 120 fixed steps per second, at most six per frame. State belongs
to one occurrence and is never saved. It resets on restore, accepted Skip, scrub, remount or a jump of
more than 2 m, but not on a passive save. Do not skip fixed steps to save time; drop only what is over
the frame limit.

## Saving

`modelPlayback` stores active clips, phase, layers, overrides, morph weights, visibility, external
clips, expressions, gaze and IK targets. It is left out when empty. Model structure is part of the Save
Contract only when a project has models. Fades, springs and preview clips are never saved.

## Optional features

| Feature | Needed when | Build option |
| --- | --- | --- |
| `model-3d` | any reachable Model or Controller model spawn | `NOVELTEA_ENABLE_MODEL_3D` |
| `model-3d-ozz` | a reachable model has a node clip or IK | `NOVELTEA_ENABLE_OZZ_ANIMATION` |
| `model-3d-vrm` | a reachable model uses VRM, MToon, gaze or IK | `NOVELTEA_ENABLE_MODEL_VRM` |

A player without a needed feature refuses the project at startup, before opening the model.

## Importing glTF as a Stage

`tools/project_authoring/model_stage_import.cpp` turns a file into an ordinary editable Stage, once. It
does not track later changes to the file. The CLI command is in [CLI](../editor/CLI.md).

- By default each root becomes a Node. Roots moved by the same clip stay together.
- A root becomes `stage-owned` only if it is independent, no clip targets it, and its matrix splits
  cleanly into position, rotation and scale. Otherwise it stays `model-owned`.
- Animated camera parents import at rest, with a warning. An infinite far plane becomes 1,000 m.
- Existing Stages are never overwritten.

## Naming

Never use roadmap labels such as "3DA" in code, schemas, flags, tests or fixtures. Say "glTF scene" for
a scene in the file; "Scene" means NovelTea's narrative record.

## Morph buffers

`ModelDrawBuffers` carries two sets of weights. `masked_morph_weights` are Character Expression weights,
scaled at each vertex by `1 - mouth_override * mouth_mask / 255`. `morph_weights` are everything else,
such as speech and blinks, and are never scaled. `RenderHost` caches a deformed buffer by both sets and the
override, so a change to any of them rebuilds it. World bounds ignore the override and stay conservative.

`evaluate_sampled_model_morphs` makes the split while a Character speaks. Otherwise every weight stays in
`morph_weights`. Weights that VRM expressions, speech or blinks add to are clamped to `[0, 1]`; only raw
morph weights keep the `[-4, 4]` range.

## Tests

- `noveltea_content_tests`: `prepared_model_tests.cpp`, `model_preparation_tests.cpp`. Real avatars run in
  `noveltea_corpus_avatar_mouth_masks`, which needs `NOVELTEA_ENABLE_EXTERNAL_MODEL_TESTS` and the
  [model cache](../../tests/assets/README.md).
- `noveltea_render_backend_tests`: `material_binder_tests.cpp`, `render_surface_pool_tests.cpp`
- `noveltea_domain_tests`: `model_binding_tests.cpp`, `humanoid_vrm_core_tests.cpp`
- `noveltea_presentation_tests`: `model_ozz_tests.cpp`, `spatial_stage_tests.cpp`
- `noveltea_runtime_tests`: `model_playback_tests.cpp`
- `noveltea_host_tests`: `stage_controller_runtime_tests.cpp`
- Rendered references: `tests/native_cli/model_reference.py`, `animated_model_reference.py`,
  `humanoid_character_reference.py`
