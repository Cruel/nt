# Save units and recovery

This page describes what a Save writes, what blocks it, how it reaches the disk safely, and how unsaved work
survives a crash or restart. Conflicts with changes on disk are in
[external changes](PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md).

## Save units

A **Save unit** is the content that one Save writes. It belongs to a resource, never to a tab: two tabs showing the
same Room share one unit and one unsaved state.

| Unit | Content |
| --- | --- |
| `record:<collection>:<id>` | The record and its metadata in `editor.yaml`. For a Room or Interactable, also its own changed Interactable Instances in `project.yaml` |
| `collection:<collection>` | A whole collection, for editors such as Variables, Traits, Assets and Tests |
| `project:settings` | Project settings; the exact paths are in `PROJECT_SETTINGS_OWNED_PATHS` |
| `project:platform-export-profiles` | `/export/runtime` and `/export/profiles` |
| `project:localization`, `project:typography`, `project:chapters`, `project:tags` | The content each name says |
| `speech:<audio-asset-id>` | The [Speech Sidecar](../../engine/ASSET.md#speech-timing) of one recording, shared by the Dialogue Editor and the Audio Asset Editor |
| `source-file:<path>` | One Lua, RML, RCSS or Shader file |
| `workflow:*`, `structure:*` | Where a change came from, for changes made outside an editor tab |
| `tool:*` | Nothing. The tab has no Project content |

`editor/src/renderer/project/save-unit-registry.ts` maps every editor type to a unit. `save-unit-registry.test.ts`
fails when a registered editor is missing. `ProjectSession::resolve_save_units()` in
`tools/project_authoring/room_session.cpp` turns unit IDs into files and fields. Neither Electron main nor the
renderer decides that mapping.

- Every command that changes content must name its `originSaveUnitId` and `persistencePolicy`. Without them it is
  rejected. Changes made outside an editor tab take both from `MUTATION_SURFACE_ATTRIBUTIONS`.
- When a command also changes another record, that part belongs to the other record's unit. The parts form one
  **atomic group** and are saved together or not at all.
- An atomic group lasts until it is saved. After that, its units can be saved separately again. Undoing a saved group
  makes a new unsaved change that is again saved as a whole.
- Saving the first timing of a recording also saves its `speechSidecar` declaration, and renaming a Line or cue also
  saves the timing and translations that name it. Each is one command, so each is one atomic group.
- An Interactable Instance has no unit of its own. Its edit belongs to the Room, Interactable or Project settings
  editor that made it.
- A unit is unsaved when its content differs from the saved document or recovery has an entry for it. Tab flags and
  the Undo position do not decide this.

## Field edits

Typing must appear at once, before the native session has accepted it. `projectEdits` in
`editor/src/renderer/commands/project-editing.ts` is the only way for editor controls to change content.

- `native-field-drafts.ts` keeps the typed value as a draft and shows it immediately. It is sent after 150 ms without
  input, or 500 ms at most while typing continues. It is not a second copy of the Project.
- A draft remembers the accepted value it started from. If that value changes first, the draft stays visible as a
  conflict and does not overwrite it. The user keeps the current value or their own; typing more does not
  resolve it.
- Address list items by stable ID, never by position. Use `recordList` and `recordItem`.
- Text that is not a legal value yet, such as `-` in a number field, is kept as pending input. It blocks Save, Undo and
  dependent commands of its unit, and is never changed to a legal value.
- Save, structural commands, Undo, Redo and Project switch send the drafts first. A rejected draft stays visible.
- A number field keeps the exact text typed, such as `1.0`, only until that field is edited elsewhere. The old text must
  not come back later, even if the value does.
- Edits from one stay in a field become one Undo step.

## What each kind of Save does

| Action | Behavior |
| --- | --- |
| **Save** (`Ctrl+S`) | Saves the unit under focus and its atomic group. That is the active tab's unit, unless focus is in a view marked `data-save-unit`, such as a waveform |
| **Save All** | Saves every unit it can. Blocked units stay unsaved |
| **Autosave** | Saves `project:settings` and `project:platform-export-profiles` shortly after an accepted edit |
| **Structural commands** | Create, rename, delete and import [save at once](PROJECT_STRUCTURAL_COMMAND_PERSISTENCE.md) |
| **Save As** | [Copies the Project](PROJECT_WORKSPACE_FORMAT.md#creating-and-copying-a-project), including unsaved work, and opens the copy |
| **Close, switch, exit** | Save no Project content. They only write recovery data |

`project-save-coordinator.ts` runs Save and Save All. Rules:

- No operation writes the whole document to disk. Closing never saves unsaved content on the user's behalf.
- A Save writes only its own fields. Other unsaved fields, even in the same file, stay unsaved.
- Save is blocked by pending input, an unresolved draft, a conflict, or an error in the saved content or in loaded
  records that depend on it. The block covers the unit's atomic group, not other units.
- Save All first tries one transaction. If the native session rejects it because some content is invalid, each atomic
  group is tried alone. After any other failure, such as a changed file, nothing is split.
- Lost YAML comments need approval before writing. Cancel leaves the unit unsaved.
- After a Save, take the saved values from the native result. Its `project.yaml` fields belong at their own top-level
  paths, so the name is at `/project/name`. Getting this wrong leaves the unit marked as unsaved.
- An edit made while a Save is running stays unsaved.

Autosave (`project-configuration-autosave.ts`) never saves another unit. If a setting belongs to an atomic group with
other content, it waits for Save All. Recovered settings from an earlier session are not saved until the user edits or
saves them. A failed Autosave is shown and is tried again after the next edit.

Export needs saved, unchanged sources. It lists unsaved owners and offers Save All, but never exports unsaved work.

Save As makes the copy the active Project. If the copy cannot be opened, it stays on disk and the original stays open.
Pending input and field drafts are copied as unsaved work and need no acceptance first.

## Writing to disk

`YamlTransactionService` (`tools/project_authoring/yaml_transaction.cpp`) has two ways to write.

**Journal**, for everything except the case below:

1. Take the writer lock and recover any earlier journal.
2. Check every target's revision.
3. Write and sync the old and new bytes, then the `prepared` manifest. Rename the journal into place and sync its
   parent folder.
4. Check the revisions again. Replace each target atomically, and sync the file and its folder.
5. Write and sync the `committed` manifest, then remove the journal.

A crash before step 5 restores every target. A crash after it keeps them all.

**Single file**, only when the user explicitly saves one existing `records/<collection>/<id>.yaml` and nothing else
changes. Under the same lock and checks, it writes and syncs a complete new file, checks the revision again, renames it
over the old one and syncs the folder. Layouts, new or deleted records, text files, Asset changes, Save All and
automatic saves always use the journal, even for one file.

Rules for changing this code:

- Do not remove a sync of file contents, a published manifest, a replaced target or its folder. A sync may go only when
  a later one covers the same folder before anyone relies on it.
- After the single-file rename, an error does not mean the Save failed. Never roll the file back; it may already hold
  someone else's change. The editor keeps its unsaved copy until the native session confirms the Save.
- On Windows folders cannot be synced, so files are replaced with write-through. Behavior after a power cut there
  depends on the file system and is not proven.
- The lock stops only NovelTea writers, so keep every revision check.
- A crash can leave a `.single-file-*.tmp` file in the journal folder. Recovery only deletes it. Never install one: it was
  not saved.

## Recovery

| File in `.noveltea/editor/` | Contents | Written by |
| --- | --- | --- |
| `native-dirty-state.json` | Accepted edits, staged text, conflicts and pending fields, with the file revisions, saved values and working values they depend on | `NativeDirtyCheckpointStore` |
| `state.json` | View state, drafts, pending input, and which unit each edit belongs to | `project-editor-metadata-service.ts` |
| `working/` | [Files for external agents](PROJECT_WORKING_SOURCE_PROJECTION.md). Not a recovery source | `NativeWorkingSourcePublisher` |

- Only the checkpoint restores content. It is replaced atomically and flushed **before** an edit is reported as
  accepted. Never weaken that order to save time. `state.json` holds no second copy of the edits.
- On Open, edits are replayed only if the Project root and ID match. Files that changed are
  [merged or marked as conflicts](PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md#changes-made-while-the-editor-was-closed).
  Opening never writes to tracked files.
- An unreadable, oversized or foreign checkpoint is moved aside as `native-dirty-state.json.quarantine-<id>` with its
  exact bytes. The saved Project opens with a warning that names the file.
- From a partly damaged checkpoint, patches are used up to the first bad batch, because later ones may depend on it.
  Valid text and pending fields are kept. Missing values are never invented.
- A checkpoint cut off in the middle is not valid JSON, so it is moved aside whole.
- The warning text is written in `native-dirty-checkpoint-store.ts`. The controller returns it with the Open result, and
  `routes/workspace.tsx` shows it.
- If a valid checkpoint cannot be replayed, the saved Project must open first. Only then is the checkpoint moved aside.
- `state.json` is moved aside in the same way when it is damaged, or when it holds edits that the checkpoint does not
  confirm.
- Linked recovery files or folders are refused. A failed archive is an error and never deletes the original.
- Metadata writes never change the saved baseline. Before a content Save, a scheduled metadata write is finished or
  cancelled, so it cannot overwrite the new state.
- A draft or tab payload is restored only when its schema matches the current one. Otherwise it is discarded.

## Closing tabs

- Closing one of several views of a unit asks nothing, unless that view has its own unapplied draft.
- Closing the last view of an unsaved unit asks **Save**, **Don't Save** or **Cancel**. Don't Save first waits for edits
  already on their way, then restores the unit's saved content everywhere it applied, including `editor.yaml` metadata.
- A Dialogue tab and an Audio Asset tab are both views of the recording's `speech:` unit, besides their own unit.
- If sending the last edits fails, the tab stays open.
- A Hotspot Focus draft belongs to its tab. It is applied only if the image, its revision and the Hotspot mode still
  match. Otherwise it is kept as unresolved work, not placed on the new image.

## Add a Save unit

1. Add the ID or editor type to `save-unit-registry.ts`, with its exact owned paths. Never claim `/`.
2. Teach `ProjectSession::resolve_save_units()` which files and fields it covers.
3. Send commands with the matching `originSaveUnitId`. For a change made outside a tab, add an entry to
   `MUTATION_SURFACE_ATTRIBUTIONS`.
4. If it lives in a new file, update the [Workspace format](PROJECT_WORKSPACE_FORMAT.md#files), the working-source
   contract and the native file list.
5. Test Save, Save All with another invalid unit, conflict, reopen with unsaved work, and two views of the same unit.

## Testing

In `editor/src/renderer/test/`:

- `save-unit-registry.test.ts`, `project-save-coordinator.test.ts`: ownership, Save, Save All and atomic groups
- `speech-save-unit.test.tsx`: Speech Sidecars, and the renames that change several units
- `native-dirty-recovery.test.ts`, `editor-project-recovery.test.ts`: checkpoints, damage and reopening
- `native-save-integration-608.test.ts`: Save, recovery and conflicts with the real native addon

`yaml_transaction_certify.cpp` and `project_session_certify.cpp` in `tools/project_authoring/` stop a real process at
each write step and check what recovery does. Tests that use the addon are skipped when it is not built.
