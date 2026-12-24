# Stage Attachment Route

Every place to change when you add a new kind of content to a Stage Node, or a field to an existing one.
Light is a good example to follow: search for `Light` and `decode_light`.

First check whether a new attachment is needed. A new look is usually a
[Material](../engine/MATERIAL.md). New movement is a [Motion Track](../engine/MOTION_TRACK.md) channel or
a [Reactive Driver](../architecture/SPATIAL_STAGE_CONTRACTS.md#reactive-drivers).

## 1. Declare it

For a new attachment only:

1. Add it to `engine/contracts/stage-node-attachments.json`: allowed spaces, conflicts and requirements.
2. Declare number and vector settings that may change at runtime under `parameters.descriptors` there.
   Range checks, Inspector fields, Save Contract defaults, bindings, Motion Tracks, Scene patches,
   Lua and saves then follow, once `stage_parameter()` and `set_stage_parameter()`
   (`spatial_stage.cpp`) can read and write the value. See
   [Attachment parameters](../architecture/SPATIAL_STAGE_CONTRACTS.md#attachment-parameters).
3. Run `node scripts/contracts/generate-stage-node-attachments.mjs`. It writes the C++ and TypeScript
   registries. Never edit those by hand.

## 2. Authoring

1. Schema: `editor/src/shared/project-schema/authoring-spatial.ts`, then the compiled form in
   `compiled-project.ts` beside it
2. References to other records: `authoring-graph-field-metadata-review.ts` in the same folder, then run
   `node editor/scripts/generate-authoring-graph-field-metadata.mjs`
3. Native checks: `tools/project_authoring/contracts.cpp`
4. Native lowering to the compiled project: `tools/project_authoring/native_authoring_shared.cpp`

## 3. Engine data

1. Type: `engine/include/noveltea/core/spatial_stage.hpp`; a new attachment joins the `StageAttachment`
   variant
2. Decoding: `engine/src/core/compiled_project_codec/spatial_decoder.cpp`
3. Validation: `engine/src/core/compiled_project_validation.cpp` and
   `engine/src/core/spatial_stage.cpp`
4. Assets, Materials and Layouts it uses: `engine/src/core/feature_contract_graph.cpp`. If you miss this,
   the files are left out of packages and preloading.
5. Evaluated result: `engine/src/core/spatial_stage.cpp`

## 4. Drawing

1. Add resources and commands to the matching `engine/src/stage_*_realizer.cpp`. See
   [Stage realization](RENDERER.md#stage-realization).
2. Carry new data to the GPU in `engine/include/noveltea/render/stage_surface_pass.hpp` and
   `engine/src/render/bgfx/bgfx_stage_surface_executor.cpp` (World), or
   `engine/include/noveltea/render/quad_batch.hpp` and
   `engine/src/render/bgfx/bgfx_geometry_submission.cpp` (Canvas).
3. A new pass also needs [views and surfaces](RENDERER.md#surfaces-and-views).

## 5. Editor

1. Add menu and forms: `editor/src/renderer/editors/stages/inspector/AddAttachmentPopover.tsx`,
   `StageLightInspector.tsx` there as an example, and
   `editor/src/renderer/editors/stages/StageAttachmentInspector.tsx`
2. Add and remove logic: `editor/src/renderer/editors/stages/spatial-record-editing.ts`
3. Focused preview: `tools/project_authoring/native_focused_preview_preparation.cpp` and
   `engine/src/host/focused_preview_presenter.cpp`
4. Selection and handles, if it has a shape: `apps/editor_preview/viewport_edit_overlay.cpp` and
   `viewport_edit_bridge.cpp` there

## 6. Changing it while the game runs

Skip what you do not need.

- **Desired, saved value:** follow [desired state](../runtime/PRESENTATION_FEATURE_ROUTE.md#2a-desired-state).
  The saved row is in `engine/src/core/save_state_codec/presentation_codec.cpp`.
- **`resolve` hooks:** `engine/src/presentation/room_stage_projection.cpp` and the
  `RoomComposition` binding in `engine/src/script/lua/bind_runtime_capabilities.cpp`
- **Motion Track channel:** `engine/include/noveltea/core/motion_track.hpp`,
  `engine/src/core/motion_track.cpp` and `engine/src/core/stage_motion_evaluation.cpp`
- **Stage Controller:** [add a Stage Controller function](../runtime/LUA_RUNTIME.md#add-a-stage-controller-function)

If an authored value affects whether an old save still fits, update
`tools/project_authoring/native_compiled_project_save_contract.cpp`. Leave unused optional fields out, so
existing projects keep their Save Contract.

## 7. Tests and documents

- `tests/core/spatial_stage_tests.cpp`: decoding, validation, evaluation, picking
- `tests/render/world_presentation_tests.cpp`: drawing
- `editor/src/renderer/test/stage-node-attachment-registry.test.ts`: C++ and TypeScript agree
- `tests/tooling/focused_preview_preparation_tests.cpp`: preview
- If a producer or reader file is new, list it in `cmake/schema_version_policy/contracts.tsv`.
- Update [Spatial Stage contracts](../architecture/SPATIAL_STAGE_CONTRACTS.md), and the
  [spatial guide](../../editor/agent-kit/guides/spatial-and-3d.md) for authors.
