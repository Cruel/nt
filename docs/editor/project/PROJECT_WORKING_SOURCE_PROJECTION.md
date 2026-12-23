# Agent-editable working sources

The editor publishes unsaved edits as ordinary files, so an external agent can read and repair them with
or without a running editor. [ADR 0002](../../adr/0002-agent-editable-working-sources.md) records why the
interface is file-based. This page also covers repairing a Project that failed to open.

## Authority

| Data | Role |
| --- | --- |
| Tracked Project files | The saved source |
| `.noveltea/editor/native-dirty-state.json` | The only recovery authority for acknowledged unsaved edits |
| `.noveltea/editor/state.json` | Renderer drafts and view state |
| `.noveltea/editor/working/` | A projection of the unsaved edits, and a place for outside proposals |

Agents edit files under `working/files/`. They must never edit the two JSON files, the manifest or the
baselines. An agent edit becomes part of the Project only when the native session accepts it and the
checkpoint is on disk. It is never saved to a tracked file until the user saves.

## Layout

```text
.noveltea/editor/working/
  manifest.json                          # editor-owned record of what was published
  files/records/rooms/hall.yaml          # unsaved source, at its normal Project path
  deletions/records/rooms/old.yaml.delete.json
  pending/records/rooms/hall.yaml.json   # field text that is not valid source yet
  baselines/<sha256>.blob                # exact bytes that were published
```

`editor/src/shared/project-workspace/working-source-contract.ts` defines the supported paths
(`isWorkingSourceOwner()`), the mapping from native owners, and the manifest schema.

- There is one working file per physical file, even when several Save units share it. For example,
  `project.yaml` holds Project settings, export settings and Interactable Instances.
- Clean files have no working file.
- A deletion is an explicit marker containing `{"deleted":true}`. A missing working file is **not** a
  deletion, and a file together with a deletion marker is an error that needs review.
- Binary Assets, ComfyUI workflows, generated media, caches and other files are not projected.
- Structured edits are written over the saved text, so comments and omissions survive. Raw text,
  including malformed YAML, is published exactly as typed.

## Publishing

`NativeWorkingSourcePublisher` runs shortly after each durable checkpoint, for the files that changed. It
writes the baseline, then the working file, and the manifest last.

- Every replace or delete first compares the file with what the editor published. If an agent changed it,
  publishing stops and the agent's file stays.
- The baseline of an agent's edit is never updated to make the edit look like the editor's own.
- Symbolic links, paths that leave the Project, oversized files and unexpected file types are refused.
- Failure loses no edits, because the checkpoint is already on disk. It is reported, and the editor must
  not claim that the files are current.

The projection is flushed before **Fix**, **Copy prompt**, **Run**, Copy As, close and Project switch. If
the final flush on exit fails, the user chooses whether to close anyway.

## Importing an agent's edits

`planOfflineWorkingSourceImport()` in `native-working-source-import.ts` reads only files named in the
manifest and writes nothing. It runs:

- **on Open**, after the checkpoint is replayed and before anything new is published
- **while the editor is open**, when the watcher in `native-editor-observer-watch-service.ts` reports a
  change. It watches only `files/`, `pending/` and `deletions/`, and checks again every five seconds in
  case an event was lost. Imports wait their turn behind editor commands.

The import requires the same Project ID and root, a trusted checkpoint and undamaged baselines. For YAML it
compares the agent's version with the published one:

- Changes that overlap no unsaved or saved change are applied as a normal native edit.
- Changes that overlap an unsaved edit are not applied. They stay in the agent's file, and the path becomes
  a conflict.
- Changes that overlap a newer saved change are applied and also marked as a conflict.
- Lua, RML, RCSS, Shader and raw YAML text is taken only if neither the editor nor the disk version moved.

These are never imported. The file is kept and a warning appears in Problems:

- YAML that became malformed, unless the editor already holds that file as raw text
- YAML where only comments or formatting changed
- a changed deletion marker, or a deleted or renamed working file
- named pending drafts, and pending text whose saved file or checkpoint has moved on
- any file whose identity, checkpoint or baseline cannot be proved

While such a file or a conflict remains, import does not refresh the projection. Other files can still be
saved. Resolve conflicts as described in
[external changes](PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md).

Before and after applying a change, the import checks the working file's hash again. A second agent edit
therefore never disappears.

## Save, Undo and Copy As

- Save writes the requested units from native state. It does not import working files first. A change that
  has not been imported stays in place, because the publisher refuses to replace or remove it.
- Undo, Redo and Discard publish the resulting native state under the same check.
- Copy As copies the checkpoint, the working files and their baselines together, and rewrites the manifest
  for the new location. If anything changes during the copy, it fails and both Projects are left intact.

## Validating without the editor

`noveltea validate` checks saved files. `noveltea validate --working` checks the unsaved view. It verifies
the checkpoint, manifest, baselines and saved revisions, then runs normal validation on a private copy of
the Project and reports problems at the working file's path. It never changes the Project or the
projection.

It fails, rather than checking only the saved files, when there is pending text, a conflicting marker,
untrusted evidence, a stale revision or a concurrent write. See `tools/editor_tool/native_cli_working_view.hpp`.

## Repair prompts

**Fix**, **Copy** and **Run** first send pending editor input to the native session, then flush the
projection. If a draft cannot be represented, the prompt is refused and the draft is kept
(`agent-working-source-draft-guard.ts`).

- Name a `working/files/` path only when main confirmed that it was published.
- Do not claim that an unsaved edit caused a problem. A difference does not prove it.
- Use `validate --working` for unsaved work and `validate` for saved work.
- Keep the prompt within the selected problems and the Project root. A changed publication or problem
  blocks Copy and Run until the prompt is made again.

The prompt is not a sandbox. The agent runs with the user's normal tool permissions.

## Repairing a Project that failed to open

`ProjectCandidateRepairService` gives the user access to a candidate that could not be admitted. The
candidate stays separate from the active Project.

- After an explicit **Fix**, the editor offers **Open Project** once the candidate is valid and its editor
  buffer has no unsaved or conflicting text.
- A repaired candidate never replaces the active Project without the user's confirmation. A watcher event
  or a finished agent is not confirmation.
- Main checks the exact candidate revision again when the user confirms. A newer change withdraws the offer.
- **Not Now** keeps the candidate and its terminal, and Problems still offers **Open Project**.
- When the user saves a repair in the candidate editor, that Save already authorizes Open.
- A failed Open does not remove the Project from Recent Projects.

An active Project can also contain invalid unsaved records. The editor then shows the exact native working
source for them. That view is for editing only, never for validation, Save, Tests or export.

## Testing

In `editor/src/renderer/test/`:

- `working-source-contract.test.ts` with `fixtures/working-source-projection/`: layout and schema
- `native-working-source-publisher.test.ts`: publishing, races and damaged evidence
- `native-save-integration-608.test.ts`: import on Open, using the real native addon
- `native-editor-observer-watch-service.test.ts`, `native-command-store.test.ts`: live import
- `repair-prompt.test.ts`, `repair-prompt-dialog.test.tsx`: prompts
- `candidate-repair-store.test.ts`, `project-candidate-revalidation.test.ts`: failed candidates

`pnpm -C editor noveltea:certify:native-cli-working` tests `validate --working` with a relocated CLI.
