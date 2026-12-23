# Native Authoring, Validation and Compiler

## Owns / does not own

Owns what happens to a Project on disk before the game can run it: reading and writing its YAML, checking it,
finding references, compiling it and preparing its files. It is C++ used by the CLI, the daemon and the editor.

Folder: `tools/project_authoring/`.

Does not own:

- **What a record means, and its schema:** [Project and entity records](../engine/OVERVIEW.md).
- **Commands, the daemon and reuse of results:** [CLI and daemon](../editor/CLI.md). Many steps after
  the semantic checks run from `tools/editor_tool/`.
- **The editor's session, Save and recovery:** [Native authoring worker](../editor/project/NATIVE_AUTHORING_WORKER.md).
- **Running the compiled game:** [runtime](../runtime/OVERVIEW.md).
- **Building an installer or app:** [export](../editor/export/EXPORT_AND_PACKAGING.md).

## How it works

`ProjectSession` holds one open Project. The CLI opens saved Projects. The editor keeps one session open with
unsaved changes in it.

1. `SourceAuthority` finds the files of the Project and gives each an exact revision.
2. The YAML codec reads each record. Contracts generated from the editor's Zod schemas check its shape and add
   the defaults.
3. The `*_semantics.cpp` files check each record and its references. The dependency graph limits an update to the
   records an edit can affect.
4. If there are no errors, `compile_native_compiled_project()` turns the Project into the compiled game. The engine's
   own decoder must accept it.
5. The artifact steps select what a package needs and prepare Shaders, media, models and notices.
6. The caller publishes the result to a cache or a package, after checking that no source has changed.

Changes go the other way: a JSON Pointer edit is applied to the session, turned into a small YAML edit, and written
in a transaction.

## Main files

In `tools/project_authoring/`:

- `room_session.cpp`: `ProjectSession`, for opening, editing, validating and saving. `RoomSession` in the same file
  holds one record
- `source_authority.cpp`: which files exist and whether they changed
- `yaml_codec.cpp`, `yaml_transaction.cpp`: reading, small edits, safe writing
- `contracts.cpp`: shape checks and defaults from the generated contracts
- `room_map_semantics.cpp`, `dialogue_scene_semantics.cpp` and the other `*_semantics.cpp`: rules by record family
- `source_analysis.cpp`: references and Messages in Lua, RML and RCSS
- `semantic_graph.cpp`: the dependency graph
- `localization_operations.cpp`, `pseudo_localization.cpp`: Message edits and test locales
- `clean_validation_cache.cpp`: saved validation results
- `native_compiled_project.cpp`: the compiler, using `native_authoring_*.cpp` to convert each part
- `native_flow_prediction.cpp`, `native_compiled_project_save_contract.cpp`: loading ahead, save compatibility
- `native_runtime_artifact.cpp`, `native_runtime_physical.cpp`, `native_runtime_media.cpp`: package contents and files
- `native_focused_preview_preparation.cpp`: what one preview needs
- `model_preparation.cpp`, `model_stage_import.cpp`: glTF and VRM models
- `authoring_node_addon.cpp`: the editor's way in
- `*_certify.cpp`: test programs

## Common changes

### Add or change a field, command or record type

Follow [the record route](../engine/RECORD_CHANGE_ROUTE.md). It covers the schema, checks, conversion, the engine's
decoder and the editor. If the field refers to something, also follow
[Adding a reference field](../editor/project/AUTHORING_DEPENDENCY_GRAPH.md#adding-a-reference-field).

### Add a check or change a message

1. For the shape of one field, use the Zod schema and, if needed, a
   [named operation](NATIVE_AUTHORING_CONTRACTS.md#checks-that-json-schema-cannot-express).
2. For rules between fields or records, edit the matching `*_semantics.cpp`.
3. Follow [Adding a diagnostic](../editor/project/PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md#adding-a-diagnostic) for the
   code, severity and what it blocks.

### Change how a Scene step or other program is compiled

1. Edit `scene_step()` or the matching function in `native_authoring_programs.cpp`, or
   `native_authoring_dialogue_interaction.cpp`.
2. Change the engine type and decoder with it: `compiled_project.hpp` and
   `engine/src/core/compiled_project_codec/`.
3. If it can load something, update `native_flow_prediction.cpp`.
4. Decide whether it must change the [Save Contract](COMPILING_AND_RUNTIME_ARTIFACTS.md#the-save-contract).
5. Run `native_compiled_project_certification`.

### Add a kind of source file

1. Add its folder or file to the discovery in `source_authority.cpp`, so changes are noticed.
2. Let `ProjectSession` read it and report errors at its path.
3. Add its revision to every saved result that depends on it, or old results will be reused.
4. Test adding, changing, removing and restoring it.

### Change what a package contains or how a file is prepared

Follow [Compiling and runtime artifacts](COMPILING_AND_RUNTIME_ARTIFACTS.md).

### Reuse a result to make validation faster

Read [Reusing validation](../editor/CLI_DAEMON.md#reusing-validation) and
[Proofs](NATIVE_AUTHORING_CONTRACTS.md#proofs) first.

## Rules

- There is one compiler and one validator, both in C++. The editor must not compile a Project or decide again whether
  it is valid. `pnpm -C editor check:native-production-closure` rejects a built editor that contains the retired
  TypeScript versions.
- Declare the shape of a record only in its Zod schema. Never copy it into C++ by hand.
- Return a complete result or an error with a stable code and path, never a partial result.
- Check that the sources are unchanged immediately before publishing anything made from them.
- All writes go through `yaml_transaction.cpp`. Refuse an edit that cannot be made safely.
- The compiled bytes must not depend on the order of records or on the computer.
- Keep unsaved content out of the saved caches.
- This code runs on the author's computer only. Do not link it into a player or build it for Web or Android.
- JSON objects are for these tools. Follow the [JSON boundary policy](JSON_BOUNDARY_POLICY.md), including how to merge
  them.

## Testing

Build the host presets as described in [Build and Verify](../build/BUILD_AND_VERIFY.md), then run the CTest cases for
what you changed:

- `native_authoring_*`: sources, YAML, contracts, each record family, graph, caches
- `native_compiled_project_certification`, `native_semantic_prediction`: compiler
- `native_runtime_*`: artifacts, files and cache
- `native_cli_*`: the same behavior through the public commands

Test an edit both as an update to an open session and with a new process. The findings must be the same.

## Read more

- [Native authoring contracts](NATIVE_AUTHORING_CONTRACTS.md): schemas, YAML, revisions, transactions, proofs
- [Dependency graph](../editor/project/AUTHORING_DEPENDENCY_GRAPH.md): references, updates, rename and delete
- [Diagnostics](../editor/project/PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md): who reports a code and what it blocks
- [Compiling and runtime artifacts](COMPILING_AND_RUNTIME_ARTIFACTS.md): compiler steps, package files, runtime cache
- [Compiled Project wire](COMPILED_PROJECT_WIRE.md): the output format
- [Schema version policy](SCHEMA_VERSION_POLICY.md): before changing any format
