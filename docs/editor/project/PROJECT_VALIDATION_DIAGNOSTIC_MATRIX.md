# Project Validation Diagnostics

Reference for the [native authoring guide](../../architecture/AUTHORING_COMPILER.md): which code reports a problem,
and what that problem blocks. The code is the complete list of diagnostics. This document lists the families, so
you can find the owner of one or add a new one.

C++ decides whether a Project is valid, for the CLI and for the editor. TypeScript code shows, filters and
classifies the results, but must not add a second opinion or veto a change that C++ accepted.

## Identity

- A diagnostic is identified by its `code`, `path`, navigation target, `ownerPaths`, severity and boundaries.
  Never test the message or category: messages can be reworded or translated.
- A diagnostic without a code gets one from its producer, category and path, with record IDs, list positions and
  locales replaced by fixed words. The message is never used. New diagnostics should have their own code.
- `path` is a JSON Pointer from the Project root. `ownerPaths` names the places responsible; by default that is
  `path`.
- `sourcePath` is relative to the Project, with a line and column. It never names a temporary file. The CLI prints
  `1:1` when a location is unknown.
- `collectProjectValidationDiagnostics()` sorts by code and path, and removes entries with the same identity.

These rules are in `editor/src/shared/project-schema/project-diagnostic-projection.ts`.

## What a problem blocks

Only errors block. Warnings and information never do.

| Boundary | An error blocks |
| --- | --- |
| `authoring` | Saving the content it belongs to |
| `runtime-package` | Play, Tests and `.ntpkg` packages, and also platform export |
| `platform-export` | Platform export only |

A diagnostic with no boundary of its own gets one from its path or its producer:

| Path or producer | Boundaries |
| --- | --- |
| `/editor/**`, `/tests/**`, other `/project/**` | `authoring` |
| `/project/name`, `/project/version`, `/settings/app/**`, export profiles and asset memory policies | `authoring`, `platform-export` |
| All other authored content, and compiler errors | `authoring`, `runtime-package`, `platform-export` |
| Shader compilation, Asset and package publication | `runtime-package`, `platform-export` |
| Export, template, toolchain and signing | `platform-export` |

Save has its own rules about unrelated and dependent records; see
[Native authoring worker](NATIVE_AUTHORING_WORKER.md#save).

## Stages

1. **Source:** files, YAML and record shape.
2. **Semantic:** each record, then references between records. The editor calls this Stage 1.
3. **Downstream:** compiling, linked files, notices, Drop Surface masks, fonts, Materials and Shaders
   (`tooling_native_project_downstream_validation.cpp`). It is skipped if the first two stages report an error.

A missing entrypoint is special. The Project can be edited and saved, and the other downstream checks still
run. Only compiling is skipped. Validate reports `COMPILER_ENTRYPOINT_REQUIRED` at `/entrypoint`, and Play or a
package reports `runtime-package.entrypoint.required`.

Preparing a Project for a preview is not validation. It can succeed without an entrypoint and can leave out
findings that do not block.

In the editor, a finished run is not always a usable one: it may have failed or been skipped. An action that needs
valid content, such as marking a translation as reviewed, must check `nativeProjectDiagnosticsReady()`. How runs are
scheduled is in [Native authoring worker](NATIVE_AUTHORING_WORKER.md#validation).

## Producers

In `tools/project_authoring/`:

| Family | File |
| --- | --- |
| `schema.*`, `source.projection`, `contract.*`, and checks inside one field such as `lua.dependencies` | `contracts.cpp` |
| `source.project`, `source.yaml`, `source.conflict`, `source.authority`, `typography.*` | `room_session.cpp` |
| `room.*`, `map.*`, `hotspot.*`, `spatial.*` | `room_map_semantics.cpp` |
| `scene.*`, `dialogue.*`, `flow.*` | `dialogue_scene_semantics.cpp` |
| `character.*`, `archetype.*` | `character_archetype_semantics.cpp` |
| `asset.*`, `animation.*` | `asset_animation_semantics.cpp` |
| `material.*` | `material_semantics.cpp` |
| `authoring.interactable.*`, `authoring.inventory.*` | `interactable_inventory_semantics.cpp` |
| `authoring.interaction.*` | `verb_interaction_semantics.cpp` |
| `authoring.trait.*`, `authoring.variable.*`, `authoring.feature.*` | `property_semantics.cpp` |
| `authoring.condition.*` | The file that checks the record holding the Condition |
| `authoring.test.*` | `test_semantics.cpp` |
| `speech.*` | `speech_semantics.cpp` |
| `localization.*` | `localization_semantics.cpp` |
| `authoring.lua.*`, `authoring.localization.*` | `source_analysis.cpp`; `authoring.rml.*` is in `room_session.cpp` |
| `model.*` | `model_preparation.cpp`, `native_authoring_shared.cpp`, `native_runtime_physical.cpp` |
| `localization.export.*`, `runtime-package.*` | `native_runtime_artifact.cpp` |

Elsewhere:

| Family | File |
| --- | --- |
| `source.portable`, `distribution-notice` | `tools/editor_tool/tooling_native_project_downstream_validation.cpp` |
| `localization.font_coverage` | `tools/editor_tool/font_coverage_tool.cpp` |
| `shader.*`, `material.shader.*` | `tools/editor_tool/tooling_native_project_shader_validation.cpp` |
| Shader compiler errors, such as `compiler_failed` | `tools/editor_tool/shader_compiler.cpp` |
| `compiled_project.*` | `engine/src/core/compiled_project_codec/`, `compiled_project_validation.cpp` |
| `compiled.*`, `domain.*` | The typed model in `engine/src/core/` |
| `runtime_package.*` | `engine/src/core/compiled_package.cpp` |
| `template-*`, `android-*`, `platform.*` and other export codes | `native_cli_platform.cpp` and `native_cli_platform_stage.cpp` in `tools/editor_tool/` |
| `template-*-mismatch`, target path codes, `authoring.settings.*` shown in the editor | `template-compatibility.ts`, `target-path-portability.ts` and `authoring-project-settings.ts` in `editor/src/shared/project-schema/` |

A cached Shader file that cannot be read or written gives a warning, and the Shader is compiled again. Other failures
have no silent fallback.

## Codes that the CLI prints differently

The public `validate` output keeps some older codes:

| Finding | CLI output |
| --- | --- |
| `source.project`, for a damaged `project.yaml` | `WORKSPACE_MANIFEST_INVALID` at `/project.yaml` |
| `source.yaml` | `WORKSPACE_SOURCE_READ` at the file |
| `source.portable` | `WORKSPACE_SOURCE_READ` |
| `hotspot.authoring.target.none` | Also adds `AUTHORING_HOTSPOT_AUTHORING_TARGET_NONE` |
| `authoring.interaction.selector-conditional` | Left out |

The conversion is in `tools/editor_tool/native_cli.cpp` and `tooling_native_project_validation.cpp`. The parity script
`editor/scripts/certify-native-unified-validation-parity.mjs` compares the two outputs, so update it when this
changes.

## Adding a diagnostic

1. Report it in the file that owns the family. Give a new stable code, the exact field as `path`, and a severity.
2. Use an error only if the content cannot work. Use a warning for something that works but is probably wrong.
3. Check that the table above gives the right boundaries. If not, set them where the diagnostic is made.
4. If it depends on another record, make sure the
   [dependency graph](AUTHORING_DEPENDENCY_GRAPH.md#adding-a-reference-field) has the edge and the field. Otherwise
   it can stay out of date after an edit.
5. Test it in the matching `native_authoring_*` CTest: valid, invalid and repaired.
