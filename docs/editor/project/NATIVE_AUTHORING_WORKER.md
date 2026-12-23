# Native authoring worker

The open Project's content, dirty state, validation and Save belong to one C++ `ProjectSession`. It runs in a
Node worker thread, and the Electron main process is its only caller. The renderer shows a copy of what the
worker has acknowledged. No TypeScript code parses, validates or writes tracked Project YAML as a second
authority.

Which Project is active, and how one replaces another, is in
[active Project session](ACTIVE_PROJECT_SESSION.md). Decisions behind the design are in
[ADR 0009](../../adr/0009-unified-incremental-project-validation.md) and
[ADR 0018](../../adr/0018-native-editor-compilation-generations.md).

## Main files

In `editor/src/main/services/`:

| File | Purpose |
| --- | --- |
| `native-editor-session-controller.ts` | Admits one Project and offers its operations to the IPC handlers |
| `native-authoring-working-project.ts` | Main's view of the working Project: owners, Save, replay |
| `native-authoring-session-bridge.ts` | Starts the worker thread and checks every message from it |
| `native-authoring-worker.ts` | The worker thread; calls the addon |
| `native-authoring-worker-contract.ts` | Schemas for worker commands, replies and events |
| `native-dirty-checkpoint-store.ts` | The recovery checkpoint file |
| `native-working-validation-worker.ts` | Starts and schedules the validation process |
| `native-semantic-graph-queries.ts` | Read-only queries over the native reference graph |

In `tools/project_authoring/`: `authoring_node_addon.cpp` is the Node-API adapter, `room_session.cpp` holds
`ProjectSession`, `source_authority.cpp` observes files, `yaml_transaction.cpp` writes them,
`semantic_graph.cpp` builds the reference graph and `source_analysis.cpp` reads Lua and RML.

In `tools/editor_tool/`: `native_working_validation_worker.cpp` is the validation process, and
`native_working_runtime_artifacts.cpp` holds its prepared runtime artifacts.

In the renderer, `editor/src/renderer/commands/command-store.ts` sends edits and Undo, and
`editor/src/renderer/project/project-save-coordinator.ts` starts Saves.

## Two native workers

- **The authoring worker** is a thread in the Electron main process. It owns the session, runs changes one at
  a time and never sends its native handle to anyone.
- **The validation worker** is a separate process, `noveltea __editor-native working-validation-worker`. It
  compiles, prepares runtime files and runs Tests from data it receives. It does not own the Project. A crash
  or timeout there loses cached work, not edits.

The bridge checks each message's schema, session, generation and order. A malformed or out-of-order message
closes the session instead of being skipped.

## Revisions and patches

An edit is a batch of JSON Pointer `add`, `replace` and `remove` operations plus the working revision it was
made against.

- A stale revision is refused.
- The whole batch succeeds or nothing changes. A batch that changes something raises the working revision by
  one, however many fields it touches. A batch with no effect does not.
- Content that is well formed but invalid in the game is accepted. It stays dirty and gets diagnostics, so an
  author can fix it later. Malformed operations are rejected.
- Text that is not yet a legal value, such as a half-typed number, stays in the pending fields and never
  enters the native Project.
- Edits are converted back to sparse YAML. A field that equals its default stays omitted, and Undo restores the
  omission. An edit that cannot be mapped to the source shape is rejected, not rewritten.

The reply, `PatchAck`, contains only the affected owners. Diagnostics are left out when the caller already has
the current set. It also says whether the reference graph is still proved; without that proof, the graph must be
queried again.

In the renderer, `executeCommandAsync`, `undoAsync` and `redoAsync` build an edit but publish it only after the
worker accepts it and the returned values match. If a reply is lost or does not match, editing stops until the
Project is reopened. Never continue from the renderer's own copy or use another writer.

A Save creates a new saved generation without changing content. Do not treat its before and after snapshots
as equal because their working revisions match.

## Observing files

The worker checks tracked files about every 200 ms. It compares the exact bytes of text sources, and the size and
time of binary Assets. Operating system notifications are hints:

- Only Linux watchers can prove that nothing changed. On Windows and macOS every check scans the files.
- If a watcher stops being reliable, the session uses full scans from then on.
- After coverage is lost, earlier results cannot be reused until a new scan succeeds.
- An unreadable binary Asset must not stop a Project from opening.

A file delta is not new Project content. The changed owners must be reconciled first; see
[external changes and conflicts](PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md).

## Save

Save takes Save-unit IDs and a working revision. `ProjectSession::resolve_save_units` maps the IDs to physical
owners and paths, and one transaction writes them all, including staged text files.

- A unit saves only its own content. For example, saving a Room includes its metadata in `editor.yaml` and its own
  changed Interactable Instances in `project.yaml`, but no other Room's.
- File revisions are checked during preparation and again at commit. A failed or cancelled Save leaves the
  edits dirty.
- Errors in the content being saved, or in loaded records that depend on it, block the Save. Unrelated invalid
  records do not. If the session cannot trust its view of the files at all, every Save is refused.
- Deleting a record that has YAML comments needs explicit approval.
- The session can hold created, deleted and renamed records as unsaved edits. Most structural commands in the
  editor save at once instead; see [structural commands](PROJECT_STRUCTURAL_COMMAND_PERSISTENCE.md).
- Deleted Layout source files move to `.noveltea/trash/layouts/` and deleted Assets to `.noveltea/trash/assets/`,
  so that Undo can restore them.
- An Asset import is staged under `.noveltea/native-asset-import/`. One transaction then publishes the record
  and its bytes. A missing-file diagnostic is ignored only when that same transaction supplies the file.
- Moving a source file also saves the references to it.

The list of Save units, Autosave and transaction details are in
[Save units and recovery](PROJECT_SAVE_UNITS_AND_RECOVERY.md).

## Recovery

Each accepted change is written and flushed to `.noveltea/editor/native-dirty-state.json` **before** the edit is
reported as successful. The checkpoint holds accepted patches, staged text, unresolved conflicts and pending
fields. It never changes tracked files.

- If the checkpoint cannot be written, the worker closes and the Project must be reopened.
- After a worker crash, main replays the last checkpoint. The renderer must still reopen the Project, because
  its revision and Undo history are uncertain. An edit in flight is not guessed.
- On Open, the checkpoint is replayed against the recorded file revisions. Files that changed meanwhile become
  conflicts.
- A damaged checkpoint, or one that cannot be replayed, is archived. The saved Project then opens with a
  warning. Never delete the original.

## Text sources and invalid YAML

Unsaved Lua, RML, RCSS and Shader text is staged in the session with the disk revision it started from.
Validation, Play and Tests use the staged text. Restoring the exact saved bytes removes the staged copy. Before
any of these operations, the renderer sends its remaining typed text and uses the resulting revision.

A record whose YAML cannot be parsed does not stop the editor from opening the Project. It is left out of the
structured view and appears as a raw `.yaml` file, which can be saved even while still invalid. This applies
only to paths that the native session has verified, never to links or unsafe paths. The CLI, Play, Tests
and export still require valid sources. In the worker, the `editorProjection` flag of `prepareCompleteWorking`
selects the tolerant view; do not use it for runtime work.

`source_analysis.cpp` finds references and managed Messages in Lua and RML without running them. Source it
cannot decode marks the analysis as incomplete.

A managed Message keeps its ID when exactly one earlier occurrence matches its structural or anchor
fingerprint. Its position in the file is used only when the source is otherwise unchanged. This is in
`tools/editor_tool/tooling_native_project_localization.cpp`.

## Validation

Editor validation has two stages:

1. **Semantic checks** run on a read-only fork of the session, so editing continues. Only the live session may
   keep the results, after it confirms that nothing changed.
2. **Downstream checks**, such as compilation, Shaders and fonts, run in the validation process.

Automatic validation waits 250 ms for edits to settle; explicit **Validate** does not. Play and Tests go before
background validation. A new revision cancels older work and its results are never published. If files change
during a run, the owners are reconciled and the run is tried once more, then fails.

The main process sends the validation process only what changed since the last generation it **acknowledged**.
An unknown base needs a full resend. The message schemas and frame limits are in
`editor/src/shared/working-validation-worker-contract.ts`. A message over the limit fails with
`editor.native-validation.payload-too-large` and restarts the connection.

Cache rules:

- The editor reads the saved validation cache (`.noveltea/cache/authoring/native-clean-current.json`) but never
  writes it or takes its lock. Only the CLI and its daemon publish it, and only for a Project without unsaved
  changes.
- Shader results for working content go to `.noveltea/cache/editor-working-shaders/`.
- Reuse needs exact source evidence. For binary Assets that means hashing the bytes, not size and time.

The stages and diagnostics are in the
[validation diagnostic matrix](PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md).

## Play, Tests and export

These use the same acknowledged generation, so unsaved work needs no Save or temporary Project copy.

- **Play** gets a lease on an immutable prepared artifact. The renderer receives a capability to fetch the
  files, a fingerprint and diagnostics, never the compiled Project. Closing Play or the Project releases the
  lease. Cache cleanup never removes files that a lease still uses.
- A reply carries only a limited preview of the artifact's diagnostics and their total number. The full list stays
  in the artifact.
- Repeating a compatible request must not compile again, hash the whole Project or restart a healthy worker.
- **Tests** mount their own lease and release it before the report is returned. Editing only a Test does not
  recompile the game. Tests use the export locale, not the preview locale. Progress messages are not
  results.
- **Export** needs a saved Project without conflicts. The validation process only assesses it; the native CLI
  transaction writes the package.

## The same session in the CLI

The CLI and its daemon use the same `ProjectSession`, but always read saved files. Two of their rules differ from
the editor's:

- `noveltea validate` retries once if the source proof is lost during the run. Commands that change the Project
  are never retried.
- `noveltea` Asset imports stage files in `.noveltea/asset-import-staging/` under `.noveltea/asset-import.lock/`.
  Recovery after a crash settles the YAML transaction first and removes only files it can prove it created.
  Anything unclear stops for manual recovery.

## Reference graph

`semanticGraph` returns records, references and their source locations for one working revision. Stale replies and
replies for another session are refused.

- `native-semantic-graph-queries.ts` filters this result for usages, search and preview updates. It must not
  infer references itself.
- Ambiguous strings are never turned into references. Owners that could not be read are listed as
  incomplete.
- Renames and deletions need a current, complete graph. The exceptions are deleting a record that is itself the
  only incomplete owner, and an explicit Force Delete when only records are incomplete.
- A change seen in the ignored working-source folder is only a hint. While it is checked, the graph cannot
  authorize changes, but the current preview and drag stay valid.

## Focused previews

`prepareFocusedWorking` collects everything one preview needs, including unsaved content, for the
`__editor-native prepare-focused-working` operation. The subjects, such as Stage, Room, Layout and Character, are
in `nativeFocusedWorkingRequestSchema`. Main checks the session
before and after, then serves the files through the preview server.

A Room preview never runs the game's bootstrap or lifecycle code. It resolves Lua query dependencies from literal
code only, so a computed query needs an explicit dependency. Stage transform edits normally use a smaller
delta; see [preview communication](../preview/ENGINE_PREVIEW_COMMUNICATION.md).

## Testing

Build the addon for the installed Electron version, then point the tests at it. Without the variable, tests that
need the real addon are skipped.

```sh
node editor/scripts/build-native-authoring-addon.mjs --addon-only
NOVELTEA_AUTHORING_NODE_ADDON="$PWD/build/native-authoring-host/noveltea-authoring-node.node" \
  pnpm -C editor exec vp test run src/renderer/test/native-editor-session-controller.test.ts
```

| Change | Tests |
| --- | --- |
| Worker messages | `native-authoring-worker.test.ts` |
| Reconcile, text sources | `native-authoring-reconciliation.test.ts` |
| Save, conflicts and reopening on real files | `native-save-integration-608.test.ts` |
| C++ session and validation | CTest names starting with `native_authoring_` |
| Validation process | `editor/scripts/certify-working-validation-worker.mjs`, `certify-working-validation-quit.mjs` |
| Editor and CLI sharing one Project on disk | `editor/scripts/certify-native-authoring-cross-system.mjs <CLI> --production`, with the addon variable set |
| Editor and CLI giving the same findings | `editor/scripts/certify-native-unified-validation-parity.mjs` |

The test files are in `editor/src/renderer/test/`.

Build the addon and the CLI from the same source before running the scripts. Otherwise their fingerprints
differ, and the result says nothing about sharing.

To measure edit cost, run `benchmark-native-addon-publication.mjs`, `benchmark-native-patch-diagnostics.mjs` or
`benchmark-native-stage-patches.mjs` from `editor/scripts/` with `NOVELTEA_AUTHORING_PROFILE=1`, passing the
addon path. They work on temporary Projects. The counters are for measurement only and never justify reuse.
