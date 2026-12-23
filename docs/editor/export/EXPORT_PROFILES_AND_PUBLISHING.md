# Export profiles and publishing

Settings, languages, Asset selection, templates, signing and how output is replaced. Start with the
[export guide](EXPORT_AND_PACKAGING.md).

## Where settings are saved

| Setting | Saved in |
| --- | --- |
| Runtime Package settings | Project, `/export/runtime` |
| Platform profiles | Project, `/export/profiles` |
| Named asset memory policies | Project, `/export/assetMemoryPolicies`, edited in Project Settings |
| Selected profile, output folder, template and signer | `~/.noveltea/config.json`, export preferences |
| Signers and tool paths | `~/.noveltea/config.json`, shared by the editor and CLI |
| Installed templates | `~/.noveltea/templates`, or `NOVELTEA_TEMPLATE_REGISTRY_ROOT` |
| Identity of the last platform export | `.noveltea/editor/`, ignored by Git |

- `exportProjectPreferenceKey()` stores personal choices under the Project ID, so they survive moving the
  folder. Two copies of one Project on the same computer therefore share them.
- Profile edits save themselves, without saving other unsaved records. The dialog shows its own draft only while an
  edit is in progress. After that the Project is what counts, including after Undo.
- The dialog waits for that save before it asks for a new assessment, and keeps the old one on screen meanwhile.
  A `superseded` result is retried without showing an error.

## Profiles

A profile's platform cannot change after it is created. The schemas are in `platform-export-contracts.ts`.

- `playerVariant` is `standard` or `devtools`. Both are optimized `release` builds. `buildFlavor: debug` is a
  different thing: an Android build for testing.
- `assetMemory` names a preset or a Project policy. The player gets only final numbers, never the policy ID. See
  [Asset memory](../../assets/ASSET_MEMORY_PROFILES.md).
- `video` overrides the Project and Asset video settings for this platform. Platforms with the same result share
  the prepared files.
- Unused Assets and Shader sources are left out. Only Developer Mode and the CLI options
  `--include-unused-assets` and `--include-shader-sources` change that. Audio Assets always stay in, because Lua
  can name them at run time.
- There is no setting for permissions. Every platform can open web links, and Android can also vibrate. Nothing
  else is requested, not even internet access on Android.

### Add a profile option

1. Add it to `platformProfileBase`, or to one platform's schema, in `platform-export-contracts.ts`. A check that a
   schema cannot express also needs C++; see
   [Native authoring contracts](../../architecture/NATIVE_AUTHORING_CONTRACTS.md).
2. If it changes the package, add it to `platform_runtime_profile()` in
   `tools/project_authoring/native_runtime_artifact.hpp`. The assessment, `--check` and the export all use that
   function, and the cache compares its whole result.
3. If it changes only the files around the package, read it in the `stage_*_export()` functions.
4. Add the control in `PackageExportDialog.tsx` and its text in
   `editor/src/renderer/i18n/locales/`.
5. Test it in `package-export-dialog.test.tsx` and `tests/native_cli/platform_commands.py`.

## Languages

Each profile, and the Runtime Package, has its own policy: a list of Supported locales, a default from that list,
and a quality level.

| Quality | Warns about |
| --- | --- |
| `development` | Missing translations |
| `release` | Also outdated translations and localized Assets |
| `reviewed-release` | Also anything marked Needs review |

- These are warnings, but an export stops until the user accepts them, or passes `--allow-localization-warnings`.
  That option accepts nothing else.
- Missing text falls back to the source language. The needed source text and files are packaged, but the source
  language does not become selectable.
- Inside the package, the default language is also the source language, and no language has a parent.
- Voice-only languages (`audioLocales`) are not part of the policy. The localized sounds for all of them are
  packaged, if the game uses the original sound.
- A localized picture or sound replaces the original. The original is left out if no selected language uses it.

## Asset selection

An Asset is kept if anything that affects the game refers to it, including possible references found in Lua. The
check covers the whole Project, not only what the player can reach: a Room nobody can enter keeps its Assets.

- Records are never left out, only Assets.
- The app icon and launch image do not count as uses. Platform exports read them separately, so they are not
  added to the `.ntpkg`.
- Fonts and localized files follow the selected languages.
- Asset files that are links, or that lie outside the Project, stop the export.

## Reusing earlier work

`load_runtime()` and `probe_saved_platform_artifact()` reuse a saved artifact only for the same compiler, source
generation and runtime profile. The files it names must still match their hashes. Platform exports do this only when
the editor starts them; from the command line they always prepare the game again. A platform profile that
differs from the Runtime Package uses a separate cache slot, so it never replaces the normal cache. See
[The runtime cache](../../architecture/COMPILING_AND_RUNTIME_ARTIFACTS.md#the-runtime-cache).

`noveltea validate` and export stay separate where they answer different questions:

- Validation checks declared files. Export proves the exact bytes it packages.
- Validation checks every notice. Export needs the notices of the included Assets, and at most 512 of them. The
  engine's own licenses have a separate limit of 512.
- Only validation checks that fonts contain every needed character.
- Only export checks templates, icons, signing and output paths.

## Templates

A template must match the platform, architecture, flavor, variant and the
[features](../../runtime/PACKAGE_EXPORT.md#features) of the compiled game. The list in the dialog is only a hint;
the CLI decides.

- With several matches the export stops with `template-ambiguous` and lists `<id>@<build>` choices. Never pick one
  by version or name.
- Only templates that the editor downloads and checks are official. Any other is untrusted, including every one
  installed with the CLI. Each export with it needs a confirmation, or `--allow-untrusted-template`.
- The dialog offers to download a template from the release that matches the editor.
- An export never installs an SDK or builds the engine.
- Tools are checked only for the platform that needs them. A wrong Android path must not block a Web export.

## Identity

The application ID and save namespace decide where a player's saves live. After a successful platform export the
CLI writes both to `platform-export-identity.json`. A later export with other values needs a confirmation, or
`--allow-identity-change`.

The CLI must never write the editor's `state.json`, because the editor could lose recovery data. The editor reads
the separate file when it opens a Project. If recording fails, the export still succeeds, with a warning.

## Signing

Signers belong to the user, not the Project. The editor remembers one per profile. In the CLI,
`--signing-profile <id>` picks one, and `--sign` works when exactly one signer fits the platform.

| Platform | Needs |
| --- | --- |
| Windows | A signing command and a verification command, each with a `{subject}` argument. `{executable}` and `{stage}` are also replaced |
| macOS | An identity, on a Mac. Entitlements and notarization are optional |
| Android | A keystore, an alias and two passwords as `env:` references, with a release profile |

Linux and Web exports cannot be signed. `validate_native_platform_export_settings()` checks all of this before
anything is written.

- Commands run directly, never through a shell.
- Never save or log signing settings outside the user config.
- Windows signs the DLLs before the EXE, after icons and version data are final. Every file is then verified.
- `timestamped` in `SIGNING_REPORT.json` is `true` only when SignTool verified it with `/tw` and gave no warning.
  Other tools give `null`, which means unknown.
- `--dmg` makes a DMG on a Mac. Only the CLI offers it.

## Replacing the output

A platform export can produce several outputs: the folder, an archive, symbols, an AppImage or a DMG.
They change together or not at all.

1. `PlatformPublicationLock` locks `<output>.noveltea-publication.lock` until the export ends. Never delete the
   lock file, or two exports could lock different files.
2. An interrupted earlier export is recovered first. `--check` reports it instead.
3. Links in the output path are refused, even with `--force`. Existing output needs `--force`.
4. Everything is built beside its final place, read back and compared.
5. The sources and packaged files are checked again.
6. `publish()` writes a journal, moves the old outputs aside, moves the new ones in, and marks the journal accepted.

`recover_publication()` finishes an accepted journal and undoes any other. It checks every output before it moves
one. If something is unclear, it stops and leaves all files for a person to look at.

A Runtime Package is staged beside its final path and replaced in one step. It replaces an existing file without
`--force`.

### Add an output file

This is for a file beside the output folder, not inside it.

1. Add its path to `export_artifacts()` in `native_cli_platform.cpp`, or it can overwrite a file without `--force`.
2. In `native_cli_platform_stage.cpp`, add a `PublicationEntry` in the `stage_*_export()` function.
   Set `remove_only` when the profile no longer asks for it, so that an old one is removed.
3. In the same file, add its kind to `publish()` and `journal_entries()`, or recovery rejects the journal.
4. Test an interrupted export in `tests/tooling/native_cli_platform_publication_tests.cpp`.

## Between the editor and the CLI

`invokeSavedNativeExport()` runs the private command `__editor-export` without the daemon. The CLI writes one JSON
object per line: progress, one request to publish, and the result.

- The editor answers the request only after `prepareCleanExportFence()` passes again.
- A result that says success without that permission is an error.
- To cancel, the editor creates a marker file that the CLI looks for between steps. This also works on
  Windows, where a signal would end the process at once. Only platform exports can be cancelled.
- Signers and tool paths travel in a private temporary file, which is deleted afterwards.
- The renderer sends the profile ID and choices, never the Project.

<!-- not-in-repo: state.json platform-export-identity.json SIGNING_REPORT.json -->
