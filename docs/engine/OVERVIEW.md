# Project Records and Public Contracts

## Owns / does not own

Owns the shape and meaning of what game authors write: Project records and their schemas, defaults
and validation, the public contracts for authors, and the Agent Kit text and references.

Does not own:

- **Loading, saving, YAML editing, and native validation and compile as services:**
  [authoring compiler](../architecture/AUTHORING_COMPILER.md). Record changes often edit
  `tools/project_authoring/`.
- **Running the records:** [runtime](../runtime/OVERVIEW.md) and [Lua](../runtime/LUA_RUNTIME.md).
- **Drawing Materials, Stages and Layouts:** [rendering](../rendering/OVERVIEW.md) and
  [runtime UI](../ui/OVERVIEW.md).
- **Editor forms and commands:** [editor](../editor/OVERVIEW.md).
- **Website guides:** `site/`; see [ADR 0022](../adr/0022-public-contracts-agent-kit-and-site-docs.md).

## How it works

A Project is a folder: `project.yaml`, a few root files such as `traits.yaml`, and one YAML file per
record under `records/`.

1. Zod schemas in `editor/src/shared/project-schema/` define every record. Native code never repeats
   them by hand: `editor/scripts/generate-native-schema.mjs` turns them into native contracts during
   the CMake build.
2. `tools/project_authoring/` reads the YAML, fills in omitted defaults, checks each record against
   the contract, then checks meaning and references.
3. It compiles the valid Project to `noveltea.compiled.project`.
4. The engine decodes, links and validates that format again, then runs it.
5. The same schemas produce the Agent Kit and website references.

The CLI and the editor share this native route. TypeScript `validate…Data()` functions serve only
focused previews and tests, so a rule added only there does not protect a Project.

## Main files

In `editor/src/shared/project-schema/`:

- `authoring-<record>.ts`: one record's schema, types and default data. Stages and Compositions are in
  `authoring-spatial.ts`
- `authoring-flow.ts`: shared references, text, Conditions, operands, Gameplay Commands
- `authoring-{features,hotspots,properties,inventories,interaction-programs}.ts`: shared parts
- `authoring-project.ts`, `authoring-records.ts`, `authoring-collections.ts`: whole Project, record
  wrappers, collection list
- `authoring-graph-field-metadata-review.ts`: reviewed dependency effect of every field
- `compiled-project.ts`: TypeScript view of the compiled format
- `schema-reference.ts`, `schema-documentation.ts`: generated references and field descriptions

Elsewhere:

- `editor/src/shared/project-workspace/sparse-record-yaml-source.ts`: defaults YAML may omit
- `tools/project_authoring/contracts.cpp`: applies the generated contracts
- `tools/project_authoring/*_semantics.cpp`: validation rules across fields and records
- `tools/project_authoring/native_authoring_*.cpp`: compile to the engine format
- `engine/src/core/compiled_project_codec/`: engine decoders and linker
- `engine/contracts/`: Lua, Stage Controller, Material, RmlUi data and Stage attachment contracts
- `editor/agent-kit/`: hand-written Agent Kit text
- `editor/src/shared/agent-kit/`: Agent Kit assembly

## Common changes

### Add a field to a record

Follow [the full route](RECORD_CHANGE_ROUTE.md#add-a-field) from schema to runtime and editor form.

### Add a Condition or Gameplay Command

These are shared by every record that uses them. Follow
[the route](RECORD_CHANGE_ROUTE.md#add-a-condition-or-gameplay-command).

### Change a validation rule

1. For the shape of one record, change its schema. If you use a new named refinement, register it in
   `native-schema-operations.ts` and implement it in `contracts.cpp`.
2. For rules across fields or records, change the matching file in `tools/project_authoring/`:
   `room_map_semantics.cpp`, `dialogue_scene_semantics.cpp`, `verb_interaction_semantics.cpp`,
   `interactable_inventory_semantics.cpp`, `character_archetype_semantics.cpp`,
   `property_semantics.cpp` or `test_semantics.cpp`.
3. If a focused preview must report it too, update the TypeScript validator.
4. If a bad package could break the runtime, also reject it in
   `engine/src/core/compiled_project_validation.cpp`.
5. Extend the test with the same name, such as `room_map_certify.cpp`.

### Add a record collection

Follow [the list](RECORD_CHANGE_ROUTE.md#add-a-collection); several inventories must agree.

### Change a public contract

1. Edit the JSON file in `engine/contracts/` and the engine code it describes. For Lua, follow
   [the Lua guide](../runtime/LUA_RUNTIME.md).
2. For Materials or Stage attachments, run `scripts/contracts/generate-materials.mjs` or
   `scripts/contracts/generate-stage-node-attachments.mjs`, and keep the generated files.
3. Run the matching [parity test](RECORD_CHANGE_ROUTE.md#contract-parity-tests).
4. Review Agent Kit pages that `node scripts/contracts/check-docs-drift.mjs` reports.

### Change the Agent Kit

1. For guidance, edit `editor/agent-kit/`. For field descriptions, edit the schema or its
   `withSchemaDocumentation`. Never edit generated references.
2. Give a new page an entry in `editor/agent-kit-provenance.json`, and link it from `GUIDE.md`.
3. Put runnable examples in `tests/doc-examples/`.
4. Read [Agent Kit](../editor/AGENT_KIT.md) for generation and sync.

## Rules

- Each format has one current version. Do not read old shapes or add aliases; follow the
  [version policy](../architecture/SCHEMA_VERSION_POLICY.md).
- Schemas are strict: unknown fields are errors.
- Reference records by collection and ID, never by label or path.
- Definitions are immutable at runtime. Live state belongs to the runtime.
- An editor `replaceData` command checks shape only. Meaning is checked by native validation.
- Lua is the only scripting language, and Script Modules are always `.lua` files.

## Testing

Build and run what you touched, as described in [Build and Verify](../build/BUILD_AND_VERIFY.md):

- `pnpm -C editor exec vp test run src/renderer/test/<file>`: `authoring-*.test.ts` per record,
  `native-schema-generation.test.ts`, `schema-reference.test.ts`
- `pnpm -C editor run check`: types and stale generated files
- CTest `native_authoring_*`: contracts, validation, graph
- `noveltea_script_lua_tests`, `noveltea_runtime_tests`: running compiled records
- CTest `native_cli_doc_examples`, `native_cli_agent_tools`: examples and Agent Kit

## Read more

Read the record's page before changing it.

- Whole Project: [Project](PROJECT.md), [Variable](VARIABLE.md), [Trait](TRAIT.md),
  [Script Module](SCRIPT_MODULE.md), [Test](TEST.md)
- World: [Room](ROOM.md), [Map](MAP.md), [Character](CHARACTER.md),
  [Interactable](INTERACTABLE.md)
- Story and actions: [Scene](SCENE.md), [Dialogue](DIALOGUE.md), [Verb](VERB.md),
  [Interaction](INTERACTION.md), [Condition](CONDITION.md), [Gameplay Command](GAMEPLAY_COMMAND.md)
- Media and visuals: [Asset](ASSET.md), [Animation](ANIMATION.md), [Motion Track](MOTION_TRACK.md),
  [Layout](LAYOUT.md), [Material](MATERIAL.md), [Shader](SHADER.md),
  [Material certification](MATERIAL_AUTHORING_CUTOVER_CERTIFICATION.md)
- Contracts across records: [Stages and Compositions](../architecture/SPATIAL_STAGE_CONTRACTS.md),
  [Features and Hotspots](../architecture/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md)
