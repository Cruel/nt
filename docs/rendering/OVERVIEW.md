# Rendering, Stages and Presentation

## Owns / does not own

Owns what the player sees of the game world: Stages, Room and Scene pictures, cameras, transitions,
motion, 3D models and the bgfx renderer.

Folders: `engine/src/presentation/`, `engine/src/render/`, `engine/src/animation/`, `engine/src/vrm/` and
the `engine/src/stage_*` and `world_*` files. Stage and model rules are in `engine/src/core/`.

Does not own:

- **Game state, Flow and saves:** [runtime](../runtime/OVERVIEW.md).
- **The frame loop and previews:** `engine/src/engine.cpp` and `engine/src/host/`; see
  [architecture](../architecture/OVERVIEW.md).
- **Layouts, menus and widgets:** [runtime UI](../ui/OVERVIEW.md).
- **Text shaping and ActiveText:** [text](TEXT_IMPLEMENTATION.md).
- **Shader and Material contracts:** [materials and shaders](MATERIALS_AND_SHADERS.md).
- **Loading and memory:** [assets](../assets/OVERVIEW.md).

## How it works

A **Stage** is a tree of Nodes with attachments such as images, meshes, cameras and input regions. Rooms
and Scenes show their pictures by mounting Stages.

1. The runtime resolves the current Room (`RoomPresentationResolver`).
2. `PresentationProjector` adds saved overrides, and `RoomStageProjection` turns the result into Stage
   Nodes. This gives one immutable `RuntimePresentationSnapshot`.
3. `PresentationCoordinator` tracks operations with an end, such as fades and camera moves.
4. `RuntimePresentationBridge` waits for assets, then passes the snapshot to the backend bound in
   `engine/src/engine.cpp`.
5. `StagePresentationBackend` prepares a complete frame. It is published only if everything succeeds.
6. Each tick, `StageTransitionBackend` and the backend sample motion. `Engine::render()` sends the result
   to `Renderer`.

The snapshot always holds the final state. Animation, loops and springs are disposable.

## Main files

Presentation, in `engine/src/presentation/`:

- `room_presentation.cpp`: who and what appears in a Room, and what can be used
- `room_stage_projection.cpp`: resolved Room to Stage Nodes
- `runtime_presentation.cpp`: snapshot, owner precedence, cameras, actors
- `presentation_coordinator.cpp`: operations, replacement, Skip, checkpoint class
- `runtime_layout_manager.cpp`: policy of mounted Layouts

Stage rules, in `engine/src/core/`:

- `spatial_stage.cpp`: transforms, lights, model poses, picking
- `feature_contract_graph.cpp`: what each Stage depends on
- `motion_track.cpp`, `reactive_driver.cpp`: motion
- `model_playback.cpp`, `prepared_model*.cpp`: models

Drawing, in `engine/src/`:

- `stage_presentation.cpp`: frames, publishing, sampling
- `stage_simulation.cpp`: fixed-step GPU Simulation Surface clocks, admission, prewarm and binding
- `stage_{canvas,world,sprite,layout_surface}_realizer.cpp`: draw data for each kind of content
- `stage_transition.cpp`: running transitions and effects
- `stage_input.cpp`: pointer to Stage hit
- `render/bgfx/`: GPU work

## Common changes

### Add a kind of Stage content, or a field to one

Follow [the attachment route](STAGE_ATTACHMENT_ROUTE.md).

### Add an effect, transition or camera move

Follow [the presentation feature route](../runtime/PRESENTATION_FEATURE_ROUTE.md) from Scene or Lua to
completion. In this area:

1. Add the request and its effect to
   `engine/include/noveltea/core/presentation_operation_contracts.hpp`.
2. Convert it in `lower_finite_operation()` (`presentation_operation_requests.cpp`), and handle it in
   `normalize()` (`presentation_coordinator.cpp`).
3. Sample it in `stage_transition.cpp`, using `TweenService`. Whole-screen blending is in
   `bgfx_world_composition.cpp`.
4. Test in `presentation_coordinator_tests.cpp` and `world_transition_tests.cpp`.

### Add a Room transition

Try a [Transition Material](../engine/SHADER.md) first. The `material` kind plays any of them, including
the built-in wipe and iris, without engine changes. For a new kind:

1. Add it to `TransitionKind` in `engine/include/noveltea/core/compiled_project.hpp`, then decode and
   check it in `compiled_project_codec/definitions_decoder.cpp` and `compiled_project_validation.cpp`
   (`engine/src/core/`).
2. Add it to `authoring-rooms.ts` and `compiled-project.ts` in `editor/src/shared/project-schema/`. Extra
   fields also go in `navigation_transition()` (`tools/project_authoring/native_authoring_shared.cpp`).
3. Offer it in `RoomEditor.tsx`, `RoomNavigationPolicyFields.tsx` and `ProjectSettingsEditor.tsx`
   (`editor/src/renderer/editors/`).
4. Reuse `RoomNavigationTransitionOperation`: accept the kind in `normalize()`, then draw and test it as
   in steps 3 and 4 above.

### Change what a Room shows or allows

1. Read [World and Room presentation](../architecture/WORLD_AND_ROOM_PRESENTATION_SPEC.md).
2. Edit `room_presentation.cpp`. If the Stage Nodes change, edit `room_stage_projection.cpp` too.
3. Check both the current Room and neighbours on a shared Stage.
4. Test in `runtime_presentation_tests.cpp`.

### Change draw order, batching or a render pass

1. Find the owner in [Renderer](RENDERER.md#modules).
2. For a new pass, reserve views and surfaces.
3. Run the matching [readback test](RENDERER.md#checking-a-change).

### Change picking

1. Check the Project first. Shape, mask, alpha threshold and tolerance are authored on
   [Input Regions](../architecture/SPATIAL_STAGE_CONTRACTS.md#input-regions).
2. Change hit rules in `spatial_stage.cpp`, masks in `spatial_region_coverage.cpp` beside it, or image
   alpha sampling in `engine/src/stage_presentation.cpp`.
3. Keep Canvas and World consistent, and drawing and picking on the same geometry.
4. Test in `spatial_stage_tests.cpp`.

### Change model import, playback or limits

Follow [Models](MODELS.md).

## Rules

- Prepare everything, then publish. A failed candidate leaves the old frame, assets and input in place.
- Backends read snapshots and operations only, never `SessionState`, Flow or JSON.
- Only `StagePresentationBackend` publishes Stage frames. Only `PresentationCoordinator` ends operations.
- Disposable effects never change picking, gameplay or saves.
- Use typed IDs. Never save occurrence IDs, animation phase or GPU handles, except the
  [model phases](MODELS.md#saving) that picking needs.
- Keep SDL, bgfx, RmlUi and Lua out of `engine/src/presentation/` and `engine/src/core/`.
- Give extracted render modules the services they need, never a full `Renderer` or `Engine`.
- Name the coordinate space of every size and scale.
- Add new stored references to the Feature Contract graph, or packages will miss files.

## Testing

Build and run what you touched, as described in [Build and Verify](../build/BUILD_AND_VERIFY.md):

- `noveltea_presentation_tests` (`tests/core/`): resolver, snapshot, coordinator, Stages, Motion Tracks
- `noveltea_render_backend_tests` (`tests/render/`): realizers, transitions, surfaces, materials
- `noveltea_host_tests` (`tests/host/`): focused previews, Stage Controllers, captures
- `noveltea_domain_tests`, `noveltea_content_tests`: VRM and prepared models
- `noveltea_tween_tests`: tweens
- `noveltea_asset_tests`: viewport and scaling formulas

Exercise Canvas blur reservation through the desired Stage parameter in the renderer test. Check
the capacity reserved at zero and the filtered pixels once the radius rises in the same case.

## Read more

- [Spatial Stage contracts](../architecture/SPATIAL_STAGE_CONTRACTS.md): identity, coordinates, lights,
  input regions, Compositions, Drop Surfaces
- [World and Room presentation](../architecture/WORLD_AND_ROOM_PRESENTATION_SPEC.md): resolving, hooks,
  navigation
- [Presentation state and transitions](PRESENTATION_STATE_AND_TRANSITION_SPEC.md): owners, planes,
  operations, checkpoints
- [Renderer](RENDERER.md): modules, frame order, surfaces, views
- [Models](MODELS.md): preparation, poses, VRM, springs
- [Animation and tweening](ANIMATION_AND_TWEENING.md): tweens and sprite animation phase
- [Motion Track](../engine/MOTION_TRACK.md): authored motion
- [Reference resolution](REFERENCE_RESOLUTION_AND_PRESENTATION_SPEC.md): coordinates, scaling, captures
- Plans: [presentation roadmap](plans/PRESENTATION_ROADMAP.md),
  [compositing](plans/COMPOSITING_AND_GRID_DEFORMATION.md)
