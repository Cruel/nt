# Compiling and Runtime Artifacts

Reference for the [native authoring guide](AUTHORING_COMPILER.md): the steps from a valid Project to the files that
Play, Tests and packages use. The CLI and the editor run the same code.

| Step | Function | Result |
| --- | --- | --- |
| Compile | `compile_native_compiled_project()` | The game data, or an error |
| Assemble | `prepare_native_runtime_artifact()` | What a package must contain |
| Prepare files | `prepare_native_runtime_physical()` | Shaders, media, models and notices on disk |
| Test catalogue | `lower_test_catalog()` | The authored Tests, kept apart from the game data |
| Publish | `publish_runtime()` | One generation in the runtime cache |

The first three are in `native_compiled_project.cpp`, `native_runtime_artifact.cpp` and
`native_runtime_physical.cpp` in `tools/project_authoring/`. The others are in `native_cli_test_catalog.cpp` and
`tooling_runtime_cache.cpp` in `tools/editor_tool/`. The editor keeps its results for unsaved content in
`native_working_runtime_artifacts.cpp` there.

A step returns a complete result or none, and stops when its caller cancels.

## Compiling

`compile_native_compiled_project()` takes one normalized Project and does the following:

1. `native_authoring_messages.cpp` gives each localized Message a number. Text stays a reference to a Message.
2. `native_authoring_shared.cpp` converts records other than programs, including Room fields, and applies their
   Archetypes. The Archetypes are also kept, for records created while the game runs.
3. `native_authoring_programs.cpp` converts Scenes and the commands in Room exits and hooks. Disabled steps and
   comments are left out. `native_authoring_dialogue_interaction.cpp` converts Dialogues, Interactions and Verbs.
4. `native_authoring_resources.cpp` adds Assets and other resources. The locale tables and rules for plurals and
   numbers are added too, so players need no localization library.
5. `validate_closure()` checks that every Asset and Layout reference has a resource.
6. `native_flow_prediction.cpp` calculates what may be needed next, for loading ahead.
7. `native_compiled_project_save_contract.cpp` calculates `saveContract`.
8. The engine's own decoder must accept the result.

The supported Scene steps are the branches of `scene_step()` in `native_authoring_programs.cpp`. Most become one
instruction with the same name. `set-variable` becomes a `gameplay-effect-batch`, and `wait` becomes a different
instruction for each kind of wait.

- **The result is deterministic.** Tables are sorted by ID. Sequences keep the author's order. The order of records
  in the source must not change the bytes.
- **Gameplay Commands keep their authored IDs.** Each ID must be unique within its program, including nested commands.
  The editor keeps the ID when a command is edited or moved.
- **Resources are not removed for being unused.** Lua can look up an ID that is only known at run time.
- **Materials are only references here.** Their data is in the separate Material manifest.

### The Save Contract

`saveContract` identifies what a saved game depends on: declarations of state, programs, the startup Lua, and the
identity of the resources they use. Project name, translations, display settings and most source file details do
not change it. An old save whose contract differs is not loaded.

`compiled_project_save_contract()` includes the compiled definitions, Stages and programs as a whole, so a new
field there is included automatically:

- Leave a new field out of the compiled data while it has its default value. Otherwise every existing save stops
  loading, even in Projects that do not use it. For a field that is always written, remove the default in this
  function, as it does for model options.
- Remove a purely cosmetic field in this function.
- Test that using the field changes the contract, and that an unchanged Project keeps its contract.

## Assembling

The artifact lists the profile, locales, Assets, Material metadata, package options and the source fingerprint.

- A path outside the Project is refused.
- Findings about translation quality stay in the artifact. The package command decides whether the author must
  accept them.
- A missing entrypoint gives `runtime-package.entrypoint.required`.

## Preparing files

Every source is compared with its admitted revision before and after an external tool uses it. Links are refused
here, even inside the Project.

- **Shaders** are compiled by the embedded compiler from the effective Materials. The result records the SHA-256 and
  size of each file. The package may contain only those files.
- **Video** is converted by the pinned FFmpeg to VP9 in WebM, with an animated WebP for transparency. Frame durations
  come from the decoded timestamps, never from an average frame rate.
- **Ogg and M4A audio** are prepared as FLAC in the same media cache. Localized audio uses the
  prepared file for each selected Audio Asset. The source remains in the Project.
- **Models** are prepared by `model_preparation.cpp`; see [Models](../rendering/MODELS.md).
- **Notices** go to `licenses/index.json`. Each is non-empty UTF-8 text of up to 1 MiB, with at most 512 in total
  and no conflicting names.

Tools write to a temporary folder. The result moves to a folder named after its content only after the sources
are checked again. A damaged folder is set aside and built again. A folder that is a link is refused.

## The runtime cache

`.noveltea/cache/runtime` holds one folder per generation, and `current` names the active one. Tests and packages use
it if it is still valid, and otherwise prepare again. If a new generation cannot be written, the command
continues with the one in memory.

- `current` is replaced atomically, after the generation is written and flushed. Before that, the publisher checks
  the sources, the pinned files and that nobody else replaced `current`.
- `.publish.lock` allows one publisher at a time. Never delete the file: a later process could then lock a
  different file with the same name.
- The manifest records the SHA-256 of every package file. Matching hashes are not enough: the game data must
  also decode.
- `current`, the generation folder and its files must not be links. A cache with such a link is not used, and a
  linked `current` is never replaced.
- A cancelled or interrupted run may leave unused folders, but never changes `current`.
- Editing only a Test does not compile the game again. A new generation is published with the new catalogue.
- Packages made with unused Assets or Shader sources are never stored as the normal cache.
- `package export --force-rebuild` makes a new generation.

A package file is staged and then replaced in one step, after a last check of the sources and pinned files. A failed
export leaves the earlier package in place.

## Testing

The checks run in a `linux-debug` build. They need `noveltea-runtime-cache-publish-certify`, and those that
use the command line need `noveltea-native-cli`.

| Change | CTest |
| --- | --- |
| Compiler, Save Contract | `native_compiled_project_certification` |
| Prediction | `native_semantic_prediction` |
| Artifact | `native_runtime_artifact_certification` |
| Shaders, media, notices | `native_runtime_physical`, `native_cli_shader_integrity` |
| Runtime cache | `native_runtime_cache_publish`, `native_cli_cold_runtime` |
| Test catalogue | `native_cli_test_catalog_certification` |

- `native_runtime_physical` is skipped without the pinned FFmpeg. A skip is not a pass.
- `noveltea-runtime-cache-publish-certify <project> --emit-native-compiled` prints the compiled game without
  writing a cache. `--emit-native-prepared` prints the artifact.
- The JSON files in `editor/src/renderer/test/fixtures/compiled-project-golden/` are decoder inputs that are
  written by hand. No tool regenerates them; edit them when the format changes. The format is described in
  [Compiled Project wire](COMPILED_PROJECT_WIRE.md).
- `editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project/` is a small valid Project shared by
  several tests. Keep its first Room and startup Lua valid.
