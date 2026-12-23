# Editor project session, saving and recovery

## Owns / does not own

Owns the open Project in the editor: opening and switching, commands and Undo, saving, recovery, changes made on disk,
the files of a Project, search, and the IPC boundary between renderer and main.

Folders: `editor/src/main/`, `editor/src/shared/` (with `project-workspace/` and `project-search/`), and `project/`,
`workspace/` and `commands/` in `editor/src/renderer/`.

Does not own:

- **What records mean:** [authoring records](../../engine/OVERVIEW.md).
- **Validation rules and compiling:** `tools/project_authoring/`; see
  [the compiler](../../architecture/AUTHORING_COMPILER.md). The C++ session described here lives there too.
- **Tabs, forms and components:** [workbench](../OVERVIEW.md).
- **Previews and Play:** [preview guide](../preview/OVERVIEW.md).
- **Building packages:** [export](../export/EXPORT_AND_PACKAGING.md).
- **Commands outside the editor:** [CLI](../CLI.md).

Some services in `editor/src/main/services/` belong to other areas, such as media, ComfyUI, terminal and export.

## How it works

The C++ `ProjectSession` owns the open Project: content, unsaved state, validation and every write to its files. The
renderer shows a copy and asks for changes.

1. **Open:** main admits a candidate in a new native worker and replays its recovery checkpoint. The old Project stays
   open until this succeeds. The renderer receives an opaque `projectSessionId`, never a path it may use.
2. **Edit:** a control calls `projectEdits`. A command turns the request into JSON patches. The renderer sends them with
   its working revision over guarded IPC.
3. **Accept:** `NativeEditorSessionController` passes them to the session in the worker. The checkpoint is written to
   disk, then the edit is confirmed. Only then does the renderer publish it.
4. **Save:** the renderer sends Save-unit IDs. The session finds the files, checks their revisions and writes one
   transaction.
5. **Outside changes:** the native observer reports changed files. The session merges them or marks conflicts.

Validation, Play preparation and Tests run in a second process. Losing it loses no edits.

## Main files

In `editor/src/`:

- `main.ts`: registers IPC handlers and connects the services
- `preload.ts`, `shared/ipc-channels.ts`, `shared/electron-api.ts`: the renderer's API
- `main/editor-ipc-trust-boundary.ts`: sender checks and argument schemas

In `editor/src/main/services/`:

- `active-project-session-service.ts`: which session is active, and its root
- `native-editor-project-open.ts`, `native-editor-project-handoff.ts`: opening and switching
- `native-editor-session-controller.ts`: operations on the open Project
- `native-authoring-working-project.ts`: revisions, Save, replay
- `native-dirty-checkpoint-store.ts`: the recovery checkpoint
- `project-candidate-repair-service.ts`: Projects that failed to open

In `editor/src/renderer/`:

- `commands/project-editing.ts`: entry point for editor controls
- `commands/builtin-commands.ts`, `command-store.ts`: command handlers; sending, Undo and Redo
- `project/project-save-coordinator.ts`, `save-unit-registry.ts`: Save, Save All and ownership
- `project/project-source-store.ts`: open Lua, RML, RCSS and Shader text
- `workspace/ProjectExplorer.tsx`: Explorer
- `routes/workspace.tsx`: connects Open, Save, conflicts and file events

In C++, `tools/project_authoring/`: `room_session.cpp` (`ProjectSession`, despite the name) and
`yaml_transaction.cpp` (writing files).

## Common changes

### Add a command

1. For a single field, use [the shared field controls](../workbench/WORKBENCH.md#editing-project-data); no new command is needed.
2. Write the handler and label in `commands/builtin-commands.ts`, returning patches and affected paths.
3. Call it through `projectEdits` with its Save unit and `persistencePolicy`.
4. If it must save at once, [register it](PROJECT_STRUCTURAL_COMMAND_PERSISTENCE.md#add-a-structural-command).
5. Test the patches, Undo and Redo in `command-bus.test.ts`.

For a new record field, follow [the record route](../../engine/RECORD_CHANGE_ROUTE.md#add-a-field) instead.

### Add an IPC channel

Follow [Adding a channel](../IPC_TRUST_BOUNDARY.md#adding-a-channel).

### Add an operation to the native session

1. Add it to `ProjectSession` and expose it in `authoring_node_addon.cpp`.
2. Add its message to `native-authoring-worker-contract.ts` and `native-authoring-worker.ts`.
3. Call it from `native-authoring-working-project.ts`. If it changes content, write the checkpoint before confirming.
4. Expose it in the controller, then add the IPC channel.

### Add or change a Save unit

Follow [Add a Save unit](PROJECT_SAVE_UNITS_AND_RECOVERY.md#add-a-save-unit).

### Change what Open or recovery restores

1. Read [Recovery](PROJECT_SAVE_UNITS_AND_RECOVERY.md#recovery).
2. Edited content belongs in the checkpoint store; drafts and view state in `project-editor-metadata-service.ts`.
3. Change replay in `native-authoring-working-project.ts`.
4. Test damaged, foreign and outdated data in `native-dirty-recovery.test.ts`.

### Change how disk changes merge

Change `RoomSession::reconcile_disk()`. The renderer's `project/native-external-projection.ts` only shows the result.

### Change Project search

Record text is indexed in `shared/project-search/project-search-index.ts`; source files in `project-source-search.ts`.

## Rules

- Only the native session changes tracked Project files. If it fails or its reply is lost, stop. Never fall back to
  another writer or to the renderer's copy.
- The renderer never sends a Project root or manifest path.
- Check the session again after every `await`, before writing or publishing.
- An edit is confirmed only after its checkpoint is on disk.
- A Save writes only its own unit. Closing saves nothing.
- Check exact file revisions before every write, and never overwrite an unknown change.
- Keep damaged or foreign recovery data in an archive file. Never delete it.
- File events are hints, not proof.
- The editor never writes the saved validation cache.
- Invalid content stays editable. Play, Tests, export and the CLI need valid sources, and export also refuses unsaved,
  conflicted or changed ones.

## Testing

Editor tests are in `editor/src/renderer/test/`; each reference below names the ones for its topic. Run single files
with `pnpm -C editor exec vp test run <file>`.

Tests with real files need the native addon and are skipped without it.
[Build it](NATIVE_AUTHORING_WORKER.md#testing) before changing Save, recovery or conflicts. For the C++ session, run the
CTest cases starting with `native_authoring_`.

## Read more

- [Active session](ACTIVE_PROJECT_SESSION.md): session lifetime, switching, reading Assets and text
- [Native worker](NATIVE_AUTHORING_WORKER.md): revisions, validation, Play preparation, reference graph
- [Save units and recovery](PROJECT_SAVE_UNITS_AND_RECOVERY.md): what each Save writes, disk safety, checkpoints
- [Structural commands](PROJECT_STRUCTURAL_COMMAND_PERSISTENCE.md): commands that save at once
- [External changes](PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md): merging, conflicts, writer lock
- [Workspace format](PROJECT_WORKSPACE_FORMAT.md): files, YAML rules, Save As, `.ntproject`
- [Working sources](PROJECT_WORKING_SOURCE_PROJECTION.md): files for agents, repairing a Project
- [IPC trust boundary](../IPC_TRUST_BOUNDARY.md): sender checks and new channels
- [Acceptance ledger](PROJECT_VALIDATION_AND_SAVING_CERTIFICATION.md): test evidence for the open issue #609, not rules
