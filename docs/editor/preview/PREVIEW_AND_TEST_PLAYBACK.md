# Play and Test Playback

Play runs the whole game inside the editor. Tests run authored steps without a person. Both use the compiled
Project that an exported game uses, and the same `runtime::RuntimeSession`. Neither may build its own version
of the runtime Project.

What a Test contains is in [Test](../../engine/TEST.md). The messages between editor and engine are in
[Engine preview communication](ENGINE_PREVIEW_COMMUNICATION.md).

## Starting Play

1. The Play tab (`FullGamePreviewEditor.tsx`) saves pending source edits into the native session, then calls
   `nativeProjectPrepareRuntime()` for the current working revision.
2. The native worker compiles that revision, including unsaved edits, and leases an immutable result.
3. `EnginePreviewServer` (`editor/src/main/engine-preview-server.ts`) publishes the lease under a handle. The
   renderer and the iframe never see file paths or the compiled Project.
4. `runtime-load-compiled-project` sends the handle. `web/widget.html` fetches the manifest and files from
   `__runtime-prepared/`, checks each size and SHA-256, and installs them only when all are correct.
5. `PreviewHost` loads them through `GameHost`, as a player does, and creates one `runtime::RunningGame`.

A newer edit never replaces the bytes behind an existing handle, and a load in progress keeps its lease. Once
installed, the iframe owns its copy. If preparation or loading fails, Play shows the error in the tab, with a
retry, and records a Preview Diagnostic.

Play and packaging never change the Project. Compiled shaders go into the prepared copy, not into Shader
records.

## Stale sessions

Play remembers the fingerprint of the source it loaded. When the Project changes, the running game continues
and the tab says it is out of date.

- **Restart with latest project** loads the new version. It is unavailable while the Project cannot compile.
- **Reload** is disabled while the session is stale, because it would bring back the old version.
- **Reset** is disabled when the current Project has blockers.
- Only `runtime-package` diagnostics block Play. Platform problems such as signing do not. The full list is
  in the [diagnostic matrix](../project/PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md).

## Inspector, Console and diagnostics

- The inspector shows the current state from debug snapshots and sends typed commands.
- Player Input lists only targets that are present and usable now, as an Interaction subject or a Room Exit.
  Do not list authored Hotspots there; a Hotspot is not a command target.
- **Console** shows what the engine reports: debug events, accepted and rejected changes, fast-forward results
  and runtime errors. Do not add transport traffic, frame rates or a history kept by the renderer.
- **Preview Diagnostics** stay after Play closes, and are cleared when the Project closes or changes. A
  preview request that was replaced must not report its failure. A success clears earlier errors for its own
  target only.

## Preview Locale

The Localization editor picks one Preview Locale, stored in local editor state. Focused previews and Play both
use it, and it may be any declared locale, supported or not. It never changes the Project's source or default
locale, and exports ignore it.

**Pseudo-localized** marks and lengthens the source text to reveal untranslatable text and tight layouts.
Placeholders, selectors, cues and markup are kept. It is generated for the preview and never stored
(`editor/src/shared/pseudo-localization.ts`).

## Play settings

These affect only the Play tab:

- **Memory target and policy** apply an asset memory limit to the running engine through
  `set-engine-settings`, normally without a restart. The renderer turns a named policy into byte limits before
  sending it. Focused previews ignore it. See
  [memory profiles](../../assets/ASSET_MEMORY_PROFILES.md).
- **Video quality** uses the editor's quick video conversion or the one an export would use.
- **Pending videos** either wait until they are converted or show a placeholder.

## Running Tests

Preparation turns every Test into a catalog entry that is either `runnable`, with a ready playback
specification, or `blocked`, with reasons. A blocked Test does not stop the others, or Play. Nothing after
this point reads authored Test records.

- **Editor:** Run Test and Run Suite run inside the native worker, through `nativeProjectRunTest()`, against
  the current working revision. Electron receives only results. A cancelled or outdated run reports nothing.
- **CLI:** `noveltea test` uses the saved Project and the cache in `.noveltea/cache/runtime/`. Runtime and Test
  catalog are checked separately, so editing a Test does not recompile the game. A missing, stale or damaged
  entry is prepared again. Unsaved edits are never written there.

Suites run in Test ID order and continue after a failure.

| File | Role |
| --- | --- |
| `tools/editor_tool/native_cli_test_catalog.cpp` | Builds the catalog |
| `tools/editor_tool/tooling_runtime_cache.cpp` | Saved cache |
| `tools/editor_tool/native_working_validation_worker.cpp` | Runs editor Tests |
| `engine/src/core/editor_runtime_protocol.cpp` | Decodes playback, encodes reports |

The decoder rejects missing fields, unknown kinds and invalid IDs. A report holds ordered events, diagnostics,
the result and `finalPublication`, the last published state.

## Recording a Test

Play can record a Test. An input is added only after the engine accepts it; rejected ones stay in the trace.
The recorder stores what was chosen, never a pointer position or Hotspot. Conversion is in
`editor/src/shared/project-schema/recorded-test-draft.ts`.

## Testing

In `editor/src/renderer/test/`: `full-game-preview-editor.test.tsx`,
`full-game-preview-bootstrap-race.test.tsx` and `preview-widget-runtime-load.test.ts` (loading, stale sessions),
`preview-locale.test.ts`, `recorded-test-draft.test.ts`, `test-playback-panel.test.tsx` and
`test-suite-editor.test.tsx`. `engine-preview-server.test.ts` covers leases and file delivery.

Natively, `noveltea_runtime_tests` and `noveltea_tooling_tests` cover the session and playback.
