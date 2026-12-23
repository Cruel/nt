# Project external changes and conflicts

A Project is a normal folder of files. Agents, source control and other editors may change it while NovelTea
is open. This page explains how the editor notices those changes, combines them with unsaved work and resolves
conflicts. Agent edits to *unsaved* files are covered in [working sources](PROJECT_WORKING_SOURCE_PROJECTION.md).

## Noticing a change

The [native worker](NATIVE_AUTHORING_WORKER.md#observing-files) observes the Project's tracked files. There is no
second watcher for them. `NativeEditorObserverWatchService` in main passes each observation to the renderer, and
the handler in `editor/src/renderer/routes/workspace.tsx` starts reconciliation.

- An observation is a hint. It carries paths and exact revisions, not content the renderer may publish.
- Without exact authority, for example after an unsafe path or a failed scan, the editor reports a problem and
  reconciles nothing.
- Every event carries its `projectSessionId`. Events from a closed or replaced session are ignored.
- `.noveltea/` and `workflows/` are not authored source.
- A change to an Asset's bytes refreshes diagnostics, previews and the Asset audit. It does not change
  records. Links from Assets to their source files are described in [Assets](../../engine/ASSET.md).
- A file with invalid YAML gets a diagnostic, which clears when the file is valid again. Other files stay
  usable and can be saved.

## Revisions

A revision is the hash of a file's exact bytes, `xxh3-128:<32 hex digits>`, or `absent`. It answers one question:
are these still the bytes this operation was based on?

- There is no revision for the whole Project. Changes are compared file by file.
- Other formats, including old `sha256:` source revisions, are rejected. Asset content hashes and package
  checksums are separate SHA-256 values.
- Renderer `projectRevision` counts changes to the document in memory. Saving does not raise it.

## Combining disk and local changes

`RoomSession::reconcile_disk()` in `tools/project_authoring/room_session.cpp` does this for every kind of YAML
file. It compares the last common saved value, the local working value and the new disk value.

| Situation | Result |
| --- | --- |
| No local edits | The disk version is adopted exactly |
| Different fields changed | Both changes are kept; the local ones stay unsaved |
| The same field, or a field and its parent | Conflict on that path |
| The same list changed on both sides | Conflict on the whole list |
| Clean record deleted on disk | The record is removed |
| Edited record deleted on disk | Conflict on the whole record |
| A record with the same ID was created on both sides | Conflict |
| Changed file has invalid YAML or a different ID | Refused; the previous state stays |

The native session's `conflictingPaths` are the only authority. The renderer shows its values but never does its
own merge. An existing conflict survives later, unrelated changes to the file.

Reconciliation waits its turn behind editor commands and checks the working revision. It removes the Undo and Redo
steps that touch changed paths.

Unsaved Lua, RML, RCSS and Shader text is never merged. If its file changes on disk, the text is kept and the whole
file becomes a conflict. Typing back to the old saved text does not resolve it.

## Conflicts

A conflict belongs to one [Save unit](PROJECT_SAVE_UNITS_AND_RECOVERY.md). It blocks ordinary Save of that unit
and leaves others alone. Saving a unit with a conflict opens a dialog:

- **Use Disk** takes the disk value for the conflicting paths only. Other unsaved fields in the same unit stay
  unsaved. It writes nothing to tracked files.
- **Keep Mine** saves the local version over the disk version. It is a normal Save with explicit permission, and
  a deleted record or file can be recreated only this way.
- **Continue Editing** closes the dialog and changes nothing.

Setting a field back to the disk value also clears its conflict.

Use Disk and Keep Mine act only on a disk revision that the session has already reconciled. A failed Save does
not allow either one: reconcile the owner first. If the file changes again afterwards, the choice is refused and
the owner must be reconciled again. Do not bypass this check.

A conflict or a failed reconcile never reloads the Project automatically.

## Changes made while the editor was closed

The recovery checkpoint stores, for each edited file, its revision, last saved value and working value. On Open the
same rules are applied to whatever is on disk now. Unresolved conflicts do not stop the Project from opening or
block other units, and opening never writes to tracked files.

Unsaved text is restored over the new file and marked as a conflict. If the file was deleted, the text is restored
only when the checkpoint proves that the file was part of the Project. Restoring never recreates the file.

## Transactions and the writer lock

Every NovelTea write to tracked files uses `YamlTransactionService` (`tools/project_authoring/yaml_transaction.cpp`),
including CLI commands and Asset import, trash and restore.

- One writer at a time holds `.noveltea/transactions/.writer-lock/`. Others fail with `WORKSPACE_BUSY`.
- Only a lock whose owner is proved dead may be taken over. If that cannot be proved, the lock counts as busy.
- Other programs ignore the lock. Each target's revision is therefore checked during preparation, under the lock
  and again before it is replaced.
- The expected revision is the one captured when the operation began. Never read a newer one later to make a write
  succeed.
- A multi-file change is journaled in `.noveltea/transactions/<id>/`. After a crash, the next holder of the lock
  completes a committed journal and undoes any other.
- If a file matches neither the recorded old nor new bytes, recovery stops with
  `WORKSPACE_TRANSACTION_RECOVERY_CONFLICT`. It keeps the journal and blocks writing. Recovery never overwrites
  an unknown change.

What a transaction must flush to disk, and in what order, is in
[Save units and recovery](PROJECT_SAVE_UNITS_AND_RECOVERY.md).

## Testing

In `editor/src/renderer/test/`:

- `native-authoring-reconciliation.test.ts`: merging, conflicts, Use Disk and Keep Mine in the native session
- `native-dirty-recovery.test.ts`, `native-save-integration-608.test.ts`: changes made while closed
- `native-editor-observer-watch-service.test.ts`: events, lost authority and old sessions
- `native-external-projection.test.ts`, `project-external-conflict-dialog.test.tsx`: renderer state and dialog

`tools/project_authoring/project_session_certify.cpp` and `yaml_transaction_certify.cpp` cover the C++ session and
transactions.
