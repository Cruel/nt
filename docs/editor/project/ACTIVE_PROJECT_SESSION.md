# Active Project Session

The Electron main process owns the authority for the open Project. The renderer receives only an opaque
`projectSessionId`. It never gains filesystem authority by sending a Project path back to main.

This document covers which Project is active and what the session ID allows. The Project's content, dirty
state and Save belong to the [native authoring worker](NATIVE_AUTHORING_WORKER.md). Sender checks and
argument parsing are in the [IPC trust boundary](../IPC_TRUST_BOUNDARY.md).

## Main files

All under `editor/src/main/services/`:

| File | Purpose |
| --- | --- |
| `active-project-session-service.ts` | `ActiveProjectSessionService`: the active and staged sessions, admitted Assets and text-source reads |
| `native-editor-project-handoff.ts` | `NativeEditorProjectHandoff`: replaces the open Project only after the next one is admitted |
| `native-editor-project-open.ts` | One Open: resolve the root, admit, recover, commit |
| `native-editor-session-controller.ts` | The admitted Project's worker, revisions and operations |
| `native-editor-observer-watch-service.ts` | Turns native observations and working-file changes into watch events |
| `project-candidate-repair-service.ts` | Repair of a Project that failed to open |

`editor/src/main.ts` connects them to the IPC channels.

## Opening, switching and closing

Every Open, including reopening the same root, uses a new worker and a new random session ID:

1. Main flushes the open Project's pending working sources and takes an activation number. A newer Open or a
   Close makes older numbers invalid.
2. The canonical root is **staged**. Only the candidate's own worker uses the staged ID; the renderer never
   receives it.
3. The worker admits the Project and replays its recovery checkpoint. Main reads the local editor state and
   the admitted Assets.
4. If the activation number is still current, the staged session becomes the active one. The previous
   worker is then disposed.

The previous Project, its worker and its unsaved edits stay in place until step 4. A failed or superseded
Open disposes only its own worker.

Close revokes the session first, then disposes the active worker and any candidates and waits for them to
stop. Closing the window or quitting also revokes the session. Creating a Project only writes it; it becomes
active through a normal Open. Save As copies the Project and never changes which one is active.

## Using the session ID

- Project-scoped requests carry `projectSessionId`, not a root or manifest path. Main gets the root from
  `requireActiveProjectRoot`, which rejects unknown, closed and earlier IDs.
- Check the session again after every `await` that precedes a write or publishes a result. Otherwise a
  switch or close can redirect work to the wrong Project.
- Destinations the user picks in a dialog, such as export output and the Save As folder, are not Project
  authority. Everything read from the Project still comes from the session's root.
- Build and cache folders, such as those for Shader compilation, are derived in main. The renderer cannot
  choose them.
- `projectSessionId` is the only name for this value. Do not add an alias.

## External changes

The native worker observes tracked Project files and reports exact revisions.
`NativeEditorObserverWatchService` forwards those reports to the renderer. Its own file watcher covers only
the ignored working-source folder, with a five-second poll as a fallback, and its events are hints that the
native import checks.

A report without complete authority, or with an unsafe path, produces diagnostics only. It never causes a
write or an automatic reconcile. The renderer ignores events for any session other than the current one.
See [external changes and conflicts](PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md).

## Admitted Assets

The session holds a snapshot of the admitted Assets: ID, kind, source path, size, content hash and video
settings. `acceptNativeProject` replaces it from native Project data, never by reading the workspace in
TypeScript.

Operations on an existing Asset name its ID. Main then checks it with `requireActiveAsset`. For thumbnails,
the source path and content hash must also match, the resolved file must stay inside the root, and the session
is checked again before the file is read. Size and orientation are compared with the decoded image.

## Reading text sources

`ActiveProjectSessionService.read` reads batches of Project-relative text files:

- A stale session returns `stale-session` for the whole batch before any file is read. If the session changes
  during the batch, none of the bytes are published.
- Results keep the request order. Each file must be a regular file inside the root, valid UTF-8 and, if the
  request gives one, match the expected content hash.
- Files are opened without following links where the platform allows it. The opened file is then compared
  with the path again.
- Limits are in `editor/src/shared/project-text-sources.ts`. Reads stop one byte past the limit, so a file
  that grows after the size check is still rejected.

## Repairing a Project that failed to open

A repair candidate is **not** an active Project. After a failed Open, `ProjectCandidateRepairService` may issue
a separate ID tied to the canonical root and its `project.yaml`.

- The candidate editor reads and saves raw `project.yaml` text only, with a revision check. It can create a
  missing manifest when other files show that the folder is a Project. It cannot patch Project state or use
  normal Save.
- Its watcher covers the candidate's source files, not the active Project. Changes trigger a read-only native
  check, and a result is dropped if the sources changed while it ran.
- Nothing opens a candidate automatically. **Open Project** appears after a successful check. Main then
  compares the source fingerprint again, blocks candidate writes and runs a normal Open. Success revokes the
  candidate; failure leaves it usable.
- Generating or copying a repair prompt changes no files. The separate **Run** action needs explicit approval
  for a weakly recognized folder and for an older or newer Project format. See [Terminal](../TERMINAL.md).

## Testing

In `editor/src/renderer/test/`: `native-editor-project-open.test.ts` and
`native-editor-project-handoff.test.ts` cover admission and switching,
`native-editor-observer-watch-service.test.ts` covers watch events, and `project-candidate-repair.test.ts` and
`project-candidate-revalidation.test.ts` cover repair. `native-editor-candidate-ipc.test.ts` runs the IPC
handlers against a real worker and is skipped unless `NOVELTEA_AUTHORING_NODE_ADDON` points to the built addon.
