# Export and Packaging

## Owns / does not own

Owns the Export tab: export profiles, checking whether a game is ready, choosing a template and signer, starting
an export and showing its result. Also owns the rules every export must follow.

Folder: `editor/src/renderer/export/`. Main files elsewhere are listed below.

Does not own:

- **The contents of a package:** [Runtime packages](../../runtime/PACKAGE_EXPORT.md).
- **Compiling the game and the runtime cache:**
  [Compiling and runtime artifacts](../../architecture/COMPILING_AND_RUNTIME_ARTIFACTS.md).
- **What each Android or Web export contains:** [Platforms](../../build/PLATFORM_EXPORT_SUPPORT.md).
- **What a template contains:** [Player templates](../../build/PLAYER_TEMPLATES.md).
- **CLI options and the daemon:** [CLI](../CLI.md).
- **Building the editor itself:** [Build and distribution](../BUILD_AND_DISTRIBUTION.md).

## How it works

There are two kinds of export. A **Runtime Package** is the game as one `.ntpkg` file. A **platform export** puts
that package into a player template, to make a game people can start.

The native CLI does both. The editor runs the same program, so it has no export code of its own.

1. `PackageExportDialog` saves profile changes with the Project. Personal choices, such as the output folder, go to
   user preferences.
2. The dialog asks for an **assessment**. The native validation worker compiles the saved Project and returns
   counts and diagnostics. No output is written.
3. `evaluatePlatformExportReadiness()` adds problems with identity, template, tools and signing.
4. On Export, main checks that everything is saved and starts the CLI through `invokeSavedNativeExport()`.
5. The CLI checks the profile, identity, template, signer and output path. It then compiles the game, or reuses
   a saved **Prepared Runtime Artifact** that matches exactly.
6. The `stage_*_export()` function for the platform builds everything beside the output and checks it.
7. The CLI asks the editor for permission to publish. The editor checks again that the Project has not changed.
8. The CLI replaces all output files as one transaction, and records the exported identity.

A Runtime Package has no template, signer or identity, and replaces one file.

## Main files

Editor, in `editor/src/`:

- `renderer/export/PackageExportDialog.tsx`: the Export tab, opened by
  `renderer/editors/project/PlatformExportEditor.tsx`
- `renderer/export/PackageExportPanel.tsx`: the result, in the bottom panel
- `renderer/export/platform-export-readiness.ts`: groups problems and finds blockers
- `renderer/export/platform-export-navigation.ts`: which control a problem opens
- `renderer/export/package-export-workflow.ts`, `platform-export-workflow.ts`: run an export
- `shared/project-schema/platform-export-contracts.ts`: profiles, templates, requests and results
- `shared/project-schema/authoring-export.ts`: Runtime Package settings and the localization policy
- `main/services/native-editor-session-controller.ts`: `assessCleanExport()` and the saved-Project check
- `main/services/native-saved-export.ts`: starts, authorizes and cancels the CLI
- `main/services/template-registry-service.ts`, `template-download-service.ts`: templates in the editor

Native, in `tools/`:

- `editor_tool/native_cli.cpp`: `package_from_native_runtime()` and `load_runtime()`
- `editor_tool/native_cli_platform.cpp`: options, checks, template registry, identity record
- `editor_tool/native_cli_platform_stage.cpp`: builds, signs and publishes each platform
- `project_authoring/native_runtime_artifact.cpp`: Asset selection, languages and quality warnings

## Common changes

### Add or change a profile option

Follow [the steps](EXPORT_PROFILES_AND_PUBLISHING.md#add-a-profile-option). An option that changes the package must
be part of the runtime profile, or an export can reuse an outdated artifact.

### Add a check before export

1. If the CLI must refuse, add it in `export_preflight()` in `native_cli_platform.cpp`, before the
   publication lock is taken. `--check` runs it too. Use a stable code.
2. To warn earlier in the editor, add it in `platform-export-readiness.ts` in the right group.
3. Give the diagnostic the path of the field, such as `/settings/app/versionName`.
   `platform-export-navigation.ts` uses it to open the right control.
4. If the user may accept the risk, add a separate `--allow-*` option and pass it in `exportSavedPlatform()`.

### Change what a platform export contains

Edit its `stage_*_export()` function in `native_cli_platform_stage.cpp`. Windows is in
`stage_native_platform_export()`. Every new file inside the output must be listed and hashed.
For a new file **beside** the output folder, follow
[Adding an output](EXPORT_PROFILES_AND_PUBLISHING.md#add-an-output-file).

### Change signing

Read [Signing](EXPORT_PROFILES_AND_PUBLISHING.md#signing).

### Change how templates are installed or chosen

Change both `template_install()` in the CLI and `template-registry-service.ts`. They share one folder but not their
code.

## Rules

- Never compile, package or publish in the renderer or main process. The CLI is the only exporter.
- Export only saved sources. Never use unsaved edits or a Play lease.
- Reuse earlier work only when the compiler, sources and full runtime profile match and the files on disk still
  have the same hashes. If in doubt, do the work again.
- Reusing a validation result never replaces the final checks of the packaged files.
- Failing to write a cache must not fail an export.
- Licenses are packaged byte for byte. A missing or changed one stops the export.
- A failed or cancelled export leaves the previous output complete.
- Never kill the CLI to cancel. It owns the transaction; `native-saved-export.ts` asks it to stop.
- `--check` writes nothing: no output, cache, shaders or identity.
- Each risk needs its own confirmation: replacing files, an untrusted template, a changed identity and
  localization warnings.
- Platform problems never block Play or a Runtime Package.
- An export never changes the Project.
- Never store output folders, template choices, signers or secrets in the Project.
- Never quietly make an unsigned export when signing was requested.

## Testing

- Editor: `pnpm -C editor exec vp test run <file>`, with files from `editor/src/renderer/test/`:
  `package-export-dialog.test.tsx`, `package-export-workflow.test.ts`, `platform-export-readiness.test.ts`,
  `native-editor-export-service.test.ts`, `template-registry-service.test.ts`
- CTest `native_cli_platform_commands`: whole exports through the CLI
- CTest `native_cli_platform_publication`, `native_cli_macos_export`, `native_cli_android_export`: staging,
  signing and recovery
- CTest `native_runtime_artifact_certification`: Asset selection and languages
- Starting a real export: [Platforms](../../build/PLATFORM_EXPORT_SUPPORT.md#testing)

A test with a fake signer shows only that the steps run, not that the signature is trusted. Report a check that this
computer cannot run as not checked, never as passed.

## Read more

- [Export profiles and publishing](EXPORT_PROFILES_AND_PUBLISHING.md): settings, languages, Asset selection,
  templates, signing, transactions
- [Asset memory](../../assets/ASSET_MEMORY_PROFILES.md): the memory policy in a profile
- [Native authoring worker](../project/NATIVE_AUTHORING_WORKER.md): saved and unsaved revisions
