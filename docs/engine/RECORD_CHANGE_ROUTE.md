# Record Change Routes

Every file to change when a Project record grows. `blockRollback` is a small complete example of a new
field; `set-profile-property` is one of a new Gameplay Command. Search for them.

## Add a field

Steps 1–4 define the field. Steps 5–8 take it to the engine. Skip 5–8 if only the editor uses it.

1. Add it to the record's schema in `editor/src/shared/project-schema/authoring-<record>.ts`. If the
   game always needs a value, make it required here and in the `default…Data()` function, even if YAML
   may omit it. Describe a non-obvious field with `withSchemaDocumentation`.
2. Say how it affects the dependency graph in
   `editor/src/shared/project-schema/authoring-graph-field-metadata-review.ts`. Add a pattern to
   `EXPLICIT_FIELD_EFFECTS`: a plain value contributes to its owner, and a reference defines an edge.
   Run `node editor/scripts/generate-authoring-graph-field-metadata.mjs`. It fails with the new
   fingerprint; put that in `EXPECTED_AUTHORING_GRAPH_FIELD_FINGERPRINTS` and run it again.
   - A reference also needs its edge in `tools/project_authoring/semantic_graph.cpp`.
3. If YAML may omit a required field, add its default to
   `editor/src/shared/project-workspace/sparse-record-yaml-source.ts`. Do not also guess a default in
   native code.
4. Add rules that span fields or records to the matching `*_semantics.cpp` file in
   `tools/project_authoring/`. Its test is the `*_certify.cpp` file
   with the same name; Property rules use `project_session_certify.cpp`. The CMake build regenerates shape
   checks from the schema.
5. Add it to the compiled format in `editor/src/shared/project-schema/compiled-project.ts` and
   `engine/include/noveltea/core/compiled_project.hpp`.
6. Compile it in `tools/project_authoring/`:
   - `native_authoring_programs.cpp`: Scene programs, and the commands in Room exits and hooks
   - `native_authoring_dialogue_interaction.cpp`: Dialogues, Verbs and Interactions
   - `native_authoring_shared.cpp`: Rooms, Characters, Interactables, Maps, Traits and other
     definitions
   - `native_authoring_resources.cpp`: Variables and media resources
   - `native_flow_prediction.cpp` and `native_runtime_artifact.cpp`: only for new Asset use
7. Decode it in `engine/src/core/compiled_project_codec/`, through the structs in
   `engine/src/core/compiled_project_wire.hpp`, and check it in
   `engine/src/core/compiled_project_validation.cpp`, which also finds most broken
   references. `linker.cpp` in the codec folder finds some others, such as missing Assets, messages and fonts.
8. Use it in `engine/src/runtime/`; see the [runtime guide](../runtime/OVERVIEW.md). For something the player
   sees, also follow the [presentation route](../runtime/PRESENTATION_FEATURE_ROUTE.md). Live changes to it are
   runtime state, never edits to the definition.
9. Add the control to `editor/src/renderer/editors/<record>/`.
10. Test the schema in `editor/src/renderer/test/authoring-<record>.test.ts` (Interactables use
    `authoring-schema-strictness.test.ts` there), native rules in the `*_certify.cpp` file, and running
    behavior in `tests/script/typed_runtime_session_*_tests.cpp`.
    Change the native golden Projects only when their compiled output changes.
11. Update the record's page in this folder.

New Scene steps and Dialogue cues that draw or play something also need the
[presentation route](../runtime/PRESENTATION_FEATURE_ROUTE.md).

## Add a Condition or Gameplay Command

1. Define it in `editor/src/shared/project-schema/authoring-flow.ts`. Update the graph metadata and,
   for optional fields, the YAML defaults as in steps 2 and 3 above.
2. Add its form to `editor/src/renderer/components/conditions/ConditionEditor.tsx` or
   `editor/src/renderer/components/gameplay-commands/GameplayCommandEditor.tsx`.
3. For a command, decide where it is allowed. Scene batches and Choice effects have their own schemas
   in `authoring-scenes.ts`. Match the `admittedKinds` lists in
   `editor/src/renderer/editors/rooms/RoomEditor.tsx` and
   `editor/src/renderer/editors/scenes/SceneEditor.tsx`.
4. Add it to `compiled-project.ts`.
5. Compile it in `lower_gameplay_condition()` or `lower_gameplay_command()` in
   `tools/project_authoring/native_authoring_programs.cpp`, and in `native_authoring_shared.cpp`
   beside it. Add new references to `semantic_graph.cpp`, and Asset or branch effects to
   `native_flow_prediction.cpp`.
6. Add the engine type to `engine/include/noveltea/core/execution_primitives.hpp`, decode it in
   `engine/src/core/compiled_project_codec/shared_values.cpp` and check it in
   `engine/src/core/compiled_project_validation.cpp`.
7. Evaluate a Condition in `engine/src/runtime/shared_evaluator.cpp`. Run a command in
   `engine/src/runtime/runtime_executor.cpp`. If it can wait or change Flow, also handle it in
   `runtime_executor_dialogue.cpp` and `runtime_executor_interaction.cpp` there.
8. If previews should report bad references, extend
   `editor/src/shared/project-schema/authoring-condition-validation.ts`.
9. Test in `editor/src/renderer/test/shared-contracts-characterization.test.ts` and
   `tests/runtime/composition_runtime_tests.cpp`.
10. Update [Condition](CONDITION.md) or [Gameplay Command](GAMEPLAY_COMMAND.md).

## Add a collection

First check that the new idea is not a Trait, a Feature or part of an existing record. Then keep these
lists in step:

1. `authoring-collections.ts`, `authoring-records.ts` (`authoringRecordSchemas`) and
   `authoring-project.ts` in `editor/src/shared/project-schema/`
2. `schemaSources` in `schema-reference.ts` there, and its example record
3. `sparse-record-yaml-source.ts` and `working-source-contract.ts` in
   `editor/src/shared/project-workspace/`
4. Graph metadata, as in step 2 of [Add a field](#add-a-field)
5. Native record families: `tools/project_authoring/contracts.cpp`, `room_session.cpp`,
   `semantic_graph.cpp` and `native_runtime_artifact.cpp` there, plus the repair list in
   `tools/editor_tool/native_cli_agent.cpp`
6. Editor: default data in `editor/src/renderer/project/entity-operations.ts`, saving in
   `editor/src/renderer/project/save-unit-registry.ts`, the form and tab in
   `editor/src/renderer/workbench/editor-registry.tsx` and `default-editors.tsx` beside it, the New
   dialog in `editor/src/renderer/wizard/new-entity/types/typed.tsx`, and icons in
   `editor/src/renderer/workspace/collection-visuals.ts`
7. If the game uses it, steps 5–8 of [Add a field](#add-a-field)
8. A page in this folder, linked from [the guide](OVERVIEW.md), and Agent Kit text

## Contract parity tests

Each file in `engine/contracts/` is compared with the real engine:

| Contract                      | Test                                                                                                       | CMake target                                    |
| ----------------------------- | ---------------------------------------------------------------------------------------------------------- | ----------------------------------------------- |
| `lua-api.json`                | `tests/script/script_runtime_tests.cpp`; its UI functions in `tests/ui/runtime_ui_action_gateway_tests.cpp` | `noveltea_script_lua_tests`; `noveltea_ui_tests` |
| `stage-controller-api.json`   | `tests/host/stage_controller_contract_tests.cpp`                                                           | `noveltea_host_tests`                           |
| `rmlui-data-model.json`       | `tests/ui/runtime_ui_data_model_tests.cpp`, `tests/ui/rmlui_custom_components_tests.cpp`                   | `noveltea_ui_backend_tests`                     |
| `stage-node-attachments.json` | `tests/core/spatial_stage_tests.cpp`, `editor/src/renderer/test/stage-node-attachment-registry.test.ts`    | `noveltea_presentation_tests`                   |
| `materials.json`              | `tests/render/material_asset_tests.cpp`, `editor/src/renderer/test/material-contract-registry.test.ts`     | `noveltea_content_tests`                        |

`pnpm -C editor run check` also reports stale generated Material and Stage attachment files.
