# Structural commands that save at once

Most edits stay unsaved until the user saves their [Save unit](PROJECT_SAVE_UNITS_AND_RECOVERY.md). Commands that
create, rename or delete records or Asset files write to disk as part of the command instead. The code calls this
`auto-commit`.

`STRUCTURAL_AUTO_COMMIT_RULES` in `editor/src/renderer/project/structural-command-persistence.ts` is the registry. An
`auto-commit` request whose command and origin are not registered is rejected before anything changes.

## Registered commands

| Action | Command | Origin | If it cannot be applied safely |
| --- | --- | --- | --- |
| New record | `entity.createRecord` | `structure:*`, `workflow:new-entity` | Keep as an unsaved edit |
| New Room that becomes the entrypoint | `transaction` | `workflow:new-entity` | Reject |
| Duplicate | `entity.duplicateRecord` | `structure:*` | Keep as an unsaved edit |
| Rename ID | `entity.renameId` | `structure:*` | Reject |
| Delete record | `entity.deleteRecord` | `structure:*` | Reject |
| Extract a Room's inline Stage | `room.extractInlineStage` | `structure:rooms` | Reject |
| Import, register or insert generated Assets | `asset.importFiles` | `structure:assets`, `workflow:asset-import`, `workflow:image-generation-assets` | Keep as an unsaved edit, unless new files were staged |
| Reimport an Asset | `asset.reimportFile` | `structure:assets` | Reject |
| Extract a texture from a model | `asset.extractModelTexture` | `workflow:model-texture-extraction` | Reject |
| Delete an Asset | `asset.deleteAsset` | `structure:assets` | Reject |
| Workflow patches, such as importing a model as a Stage | `project.applyPatch` | `workflow:*` | Reject |

The registry also lists `project.setExplorerOptions`, `project.setHiddenCollections` and `editor-local:*` patches. They
change local editor state, and no screen sends them today.

Metadata edits (label, description, tags, color), Chapters, Tags and the entrypoint in Project settings are ordinary
unsaved edits. The Explorer has no command to move or reorder records.

## How one is saved

1. `buildAutoCommitPlan()` calculates the change against the **saved** document, together with its inverse, any ID
   changes and any Asset file operation.
2. `submitNativeCommand()` in `editor/src/renderer/commands/command-store.ts` checks that the change does not touch a
   path with unsaved edits.
3. The native session accepts the edit. The editor then saves exactly the changed paths of the affected owners in
   one transaction.
4. The renderer publishes the change and updates its saved baseline. If saving fails, the native edit is rolled
   back and the command fails.

Commands run one at a time. Another command, Undo or Redo is refused while one is waiting.

## Rules

- A structural command never writes unrelated unsaved edits. If it overlaps one, it is rejected or kept as an
  unsaved edit, as shown in the table.
- Deleting a record discards that record's own unsaved edits, even invalid ones. Nothing else is exempt from the
  overlap check. Undo restores the last **saved** version, not the discarded edits.
- All files change in one journaled transaction: records, references, `editor.yaml`, translations, and Asset bytes
  being published, moved to trash or restored.
- Undo and Redo of these commands also save at once, by the same route.
- Imported files are staged outside the Project's Assets until the transaction publishes them. If it fails, the
  copies are moved to trash. Files that existed before the command stay in place.
- A forced delete does not rewrite the references that remain.
- A rename moves local recovery data from the old ID to the new one.
- Renaming an Audio Asset moves `speech/<id>.json`, and deleting one removes it. Renaming a Dialogue rewrites the
  timing tracks that name it in every recording. Timing that already names the new ID blocks the rename.
- Renaming a Line or a cue is not a structural command. It is an [atomic group](PROJECT_SAVE_UNITS_AND_RECOVERY.md) of
  unsaved edits: `dialogue.renameSegment` or `dialogue.renameCue`.
- YAML comments that would be lost need the user's approval. Cancel rolls the command back and is not an error.
- The CLI commands `noveltea entity create`, `rename` and `delete` use the same transaction writer.

## Add a structural command

1. Add a rule to `STRUCTURAL_AUTO_COMMIT_RULES`. Choose `convert-to-manual-save` only if the edit is safe to leave
   unsaved.
2. Send the command with `persistencePolicy: 'auto-commit'` and the registered origin. Origin names are in
   `editor/src/renderer/project/save-unit-registry.ts`.
3. If it moves files, return one filesystem operation from `buildAutoCommitPlan()`. `nativeAssetTransition()` in
   `command-store.ts` turns it into the native move, and into its reverse for Undo. Only one is allowed per command, and
   only Asset files are supported. Moving other files needs a new transition in `ProjectSession::save_owners()`.
4. If it changes an ID, provide the identity remap.
5. Update the table above and add tests for success, overlap, rejection, Undo and Redo.

## Testing

In `editor/src/renderer/test/`: `command-bus.test.ts` (classification), `native-command-store.test.ts` (saving, overlap,
rollback), `native-room-extraction-persistence.test.tsx`, `project-explorer.test.tsx` and `save-unit-registry.test.ts`.
