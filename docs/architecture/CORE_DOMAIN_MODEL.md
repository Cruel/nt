# Domain Model and Compiled Project

## Owns / does not own

Owns the typed data the engine works with: IDs, definitions, values and state, and how the compiled game, packages
and saves are read into it.

Folders: `engine/src/core/`, `engine/src/boundary/` and their headers under `engine/include/noveltea/`.

Files in `core/` belong to several libraries. Some are explained in other guides:

- **Stages, motion, models and presentation contracts:** [rendering](../rendering/OVERVIEW.md).
- **Rich text, typography, subtitles:** [text](../rendering/TEXT_IMPLEMENTATION.md).
- **Flow execution, clocks, saving and profiles:** [runtime](../runtime/OVERVIEW.md).
- **`editor_*` protocols and the asset profiler:** [preview and debugging](../editor/preview/OVERVIEW.md).

Does not own:

- **What a record means to an author:** [Project and entity records](../engine/OVERVIEW.md).
- **Producing the compiled game:** [native authoring](AUTHORING_COMPILER.md).
- **Library boundaries and the frame loop:** [architecture](OVERVIEW.md).

## How it works

The same content exists in four forms:

| Form | Where | Changes |
| --- | --- | --- |
| Authored records | YAML on disk | by the author |
| Compiled game | JSON, `noveltea.compiled.project` | never edited |
| `CompiledProject` | Immutable C++ definitions and programs | never |
| `SessionState` | Progress of one playthrough | by the runtime |

1. The compiler writes the compiled game. The engine never reads authored records.
2. The compiled-project codec decodes it into plain structs, and the linker attaches Properties and Traits.
   `CompiledProject::create()` checks the result, including references between records, and builds an index for each
   ID type.
3. The package codec reads the manifest and Shader and Material metadata. `LoadedCompiledPackage` combines them after
   checking files, sizes, checksums and Materials.
4. `load_running_game()` turns the package into a `RunningGame`. JSON has ended by then.
5. The session reads definitions through `find_*()` functions and changes only `SessionState`.
6. A save holds the lasting part of `SessionState`, and the Save Contract of the game that wrote it.

A **Property** is read through `PropertyResolver`: first the runtime override, then the authored value, then an
attached Trait, then the default. Only overrides are stored and saved.

`MessageRealizer` turns a Message ID into text. It picks the locale, falls back to the source language, and applies
plurals, arguments and number formats.

## Main files

Headers are in `engine/include/noveltea/core/`, sources in `engine/src/core/`.

Data:

- `strong_id.hpp`, `domain_ids.hpp`: a separate type for each kind of ID
- `compiled_project.hpp`: every definition and program
- `execution_primitives.hpp`: Conditions, Gameplay Commands, waits, flow targets
- `flow.hpp`: flow frames, blockers and return destinations
- `runtime_value.hpp`, `property.hpp`, `property_resolver.cpp`: values and Properties
- `session_state.hpp`: all state of a playthrough
- `save_state.hpp`: the saved part of it
- `result.hpp`, `diagnostic.hpp`: errors

Reading and writing:

- `compiled_project_codec/`: decoders by area, and `linker.cpp`
- `compiled_project_validation.cpp`: checks across the whole game, such as a reference to a missing Room
- `compiled_project.cpp`: `create()`, structure checks and indexes
- `compiled_package_codec.cpp`, `compiled_package.cpp`: manifest and package assembly
- `save_state_codec/`: save files
- `json_decoder.hpp`, `json_access.hpp`: shared JSON reading
- `player_bootstrap.cpp`: `player.json`
- `message_realization.cpp`: localized text
- `engine/src/boundary/running_game_loader.cpp`: package or loose JSON to `RunningGame`

## Common changes

### Add or change a field, Gameplay Command or record type

Follow [record change routes](../engine/RECORD_CHANGE_ROUTE.md). In this area: the struct, its decoder, `linker.cpp`,
and its checks in `compiled_project_validation.cpp`, including any reference to another record. Test good and bad input
in `tests/core/compiled_project_wire_tests.cpp`.

### Add state that a playthrough remembers

1. Add it to `SessionState`, with a typed setter that refuses invalid values.
2. If it must survive a save, follow [the save steps](../runtime/OVERVIEW.md#add-something-to-the-save-file): add it to `save_state.hpp`, and write, read
   and check it in `save_state_codec/`.
3. Test in `tests/core/session_state_tests.cpp` and `tests/core/save_state_tests.cpp`.

If it can be recomputed or only affects drawing, do not store it here.

### Add a file or entry to a package

1. Describe it in `compiled_package.hpp`, and read it in `compiled_package_codec.cpp`.
2. Check its path, size and checksum in `compiled_package.cpp`.
3. Write it in the [compiler](COMPILING_AND_RUNTIME_ARTIFACTS.md).
4. Test in `tests/core/compiled_package_tests.cpp`.

### Add a kind of ID or reference

Add a `StrongId` alias in `domain_ids.hpp`. If a reference can point to several kinds, use a `std::variant`, never a
kind and a string.

## Rules

- `CompiledProject` never changes after it is created. Do not keep pointers into it beyond the game's lifetime.
- `SessionState` is the only store of progress. Backends, UI, Lua and the debugger hold no gameplay state.
- Never save renderer, UI, audio, tween, Lua VM or coroutine state.
- JSON stays in codecs. See the [JSON boundary policy](JSON_BOUNDARY_POLICY.md).
- A decoder accepts only the current shape, and publishes everything or nothing.
- Author input must never reach an assertion, an exception or an unchecked lookup. Return `core::Result` with
  diagnostics.
- Use variants that every visitor handles in full. No entity base class, downcasts or RTTI.
- Some IDs are unique only within their owner. Always pass the owner with a Feature, Exit, Inventory or identity
  Property.

**Deliberately absent.** Do not add these back:

- an importer or package reader for the old engine's projects
- a second authoring or runtime schema, or a `ProjectDocument` or `ProjectModel` layer with controllers
- saves or messages kept as JSON
- a generic bag of entity properties
- JavaScript, Duktape, or Lua bindings kept for compatibility

## Testing

- `noveltea_domain_tests`: definitions, values, results
- `noveltea_content_tests`: compiled game, packages, `player.json`, settings, JSON access
- `noveltea_runtime_tests`: session state, Flow
- `noveltea_presentation_tests`: saves (`save_state_tests.cpp`)
- `noveltea_fuzz_compiled_project_decoder`: malformed input
- `json-boundary-policy` and `noveltea-schema-version-policy`, both part of `cxx-policy`

## Read more

- [Collections and relationships](DOMAIN_COLLECTIONS_AND_RELATIONSHIPS.md): what each collection becomes, and rules
  for Locations, Exits, calls, Traits and Archetypes
- [Compiled Project wire](COMPILED_PROJECT_WIRE.md): the JSON format
- [JSON boundary policy](JSON_BOUNDARY_POLICY.md): before using JSON in a new file
- [Schema version policy](SCHEMA_VERSION_POLICY.md): before adding or changing a format, protocol or cache
- [Package contents](../runtime/PACKAGE_EXPORT.md): the `.ntpkg` file
- [Execution and capabilities](RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md): how the runtime changes state
