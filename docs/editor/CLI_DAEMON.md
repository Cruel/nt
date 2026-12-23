# CLI Daemon and Validation Reuse

Reference for the [CLI and daemon guide](CLI.md): who runs a Project command, and when an earlier result
may be used again.

## Processes

All of these are the same installed `noveltea` executable, started with a private first argument:

| Process | Argument | Work |
| --- | --- | --- |
| Broker | `__daemon-broker` | One per user, protocol and build identity. Queues requests and starts workers |
| Owner | `__daemon-owner` | One per Project folder. Holds the open Project and runs short reads and edits |
| Disposable worker | `__daemon-disposable` | One heavy job, then exits |

The broker is in `tools/editor_tool/tooling_daemon_broker.cpp`. The client, owner and disposable worker are
in `native_cli_daemon.cpp`. At most eight workers run, and idle owners above seven are stopped
early. An unused owner stops after 5 minutes and the broker after 10 (`tooling_daemon_broker.hpp`).

`main()` in `native_cli.cpp` decides where a command runs:

- **Owner:** `validate`, `usages`, `fmt`, `agent sync`, `entity`, `localization`, `stage import-gltf` and
  the `asset` commands.
- **Disposable worker:** `shaders compile`, `test`, `package export`, `platform export`, `comfyui run`.
- **In the calling process:** everything else, including `validate --working`, `narrative`, `render` and
  `project`, and `test` when the runtime cache is already current.

`--no-daemon` or `NOVELTEA_NO_DAEMON=1` runs every command in the calling process with the same rules and
output. The CLI and the editor do not share a session. They meet only through files on disk.

## Requests

- The client sends its request without asking for the status first. Only a failed *connection* may start
  the broker and send the request again.
- After a request was sent, a mutation or heavy job is never repeated, because it may already have been
  committed. A failed read may run again in the calling process. A cancelled request is not repeated.
- A heavy job works on a snapshot of the Project that the owner pinned. The owner compares the sources
  before and after taking it, and the job cannot publish a result for changed sources.
- Worker output must never mix with the JSON reply. Embedded tools that print to stdout are silenced.
- Tests start their own daemon with `NOVELTEA_CLI_CERTIFICATION=1` and
  `NOVELTEA_CLI_CERTIFICATION_DAEMON_RUNTIME_ROOT`.

## Reusing validation

`validate` can reuse work at three levels:

1. The broker returns a complete earlier result (`prove_exact_validation_result()` in `tooling_daemon_broker.cpp`). Not on Windows.
2. The owner checks only changed records and whatever depends on them, and reuses font, shader, Material
   and portable-source checks (`tooling_native_project_downstream_validation.cpp`,
   `tooling_native_project_shader_validation.cpp`). On Linux it compiles several Shaders at once;
   `NOVELTEA_DISABLE_PARALLEL_SHADER_COMPILE=1` makes it compile one at a time.
3. A new process reads the clean validation cache in `.noveltea/cache/authoring/`
   (`tools/project_authoring/clean_validation_cache.cpp`).

These rules apply to all of them:

- **Bytes are the proof.** Size, modification time and watcher events may decide what to read again. They never
  replace the exact check before the owner publishes a new result or a file is written. That check must notice
  a binary Asset replaced with the same size and time.
- **A healthy watcher is trusted between requests.** Any event discards the earlier result, even if size
  and time are unchanged. A file changed without an event, and with the same size and time, may go unnoticed
  until the next full check. That trade was accepted on purpose; see
  [the accepted decisions](../architecture/NATIVE_AUTHORING_CONTRACTS.md#source-revisions).
- **When in doubt, check everything.** If a watcher is missing, overflows or cannot cover a file, such as
  a linked file outside the Project, scan or hash instead.
- **No shortcuts for a kind of edit.** Do not skip work because an edit "only changes a label". Make the
  reuse follow the real inputs, and do the full work if the effect of a change cannot be proven.
- **Keep only repeatable failures.** Authored errors may be reused. Failed tools, unreadable files and
  partial output are never kept. See `exact_validation_result_reusable()`. A failed incremental check never
  becomes the baseline for the next one.
- **Old diagnostics never return.** After an edit made while no owner ran, unchanged records may be
  restored, but the result is assembled again. A different `project.yaml` or validator identity discards
  the whole cache.
- **Saved and unsaved stay apart.** Unsaved editor changes never enter the clean cache.
- **The cache is optional.** A missing, read-only or damaged cache never makes validation fail.
- **Installed files count too.** A complete result also depends on the installed system Assets and the build
  identity.
- **Looking does not change the proof.** Inspecting a record never changes what validation has kept.

### The cache writer

Only one process per Project writes the clean cache. It holds an operating system lock on
`native-clean-writer.lock` in the cache folder. Others still read the cache and retry the lock every five
seconds. The file is never deleted: a second process could lock its replacement while the first still
holds the old one. The writer waits until sources have been quiet for five seconds, and does not rewrite
identical content. After `daemon stop`, an owner may still be finishing its last write, so a test that
damages the cache must take the lock first.

## Testing

- Compare a running owner with a fresh process: valid, invalid, removed and restored records, Assets
  replaced with the same size, and edits during the request.
- Assert how much work was done, such as records checked or files hashed, from the public `validate`
  command. `NOVELTEA_VALIDATION_WORK_PROFILE` reports the counters; see
  [CMake options](../build/CMAKE_OPTIONS.md).
- Never turn a measured time into a pass or fail limit in CI.

The CTest cases are `native_cli_daemon_owner`, `native_cli_daemon_idle_validation`,
`native_cli_shader_validation_cache`, `native_cli_portable_validation_cache`,
`native_cli_incremental_validation_certification` and `native_cli_cache_writer_editor_interop`.

## Related

- [Native authoring worker](project/NATIVE_AUTHORING_WORKER.md): source authority and the editor's session
- [Native authoring contracts](../architecture/NATIVE_AUTHORING_CONTRACTS.md): transactions and proofs
- [Compiling and runtime artifacts](../architecture/COMPILING_AND_RUNTIME_ARTIFACTS.md#the-runtime-cache): compiled runtime
  and Test catalog caches
