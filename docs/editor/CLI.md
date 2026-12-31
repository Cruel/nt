# CLI and Daemon

## Owns / does not own

Owns `noveltea`, the one public command-line program, the background daemon that keeps Projects open for it,
and the `noveltea narrative` commands.

Folders: `tools/editor_tool/` and `tools/narrative/`.

Does not own:

- **Project rules, saving and compiling:** `tools/project_authoring/`; see
  [Authoring compiler](../architecture/AUTHORING_COMPILER.md).
- **The open Project in the editor:** the [native authoring worker](project/NATIVE_AUTHORING_WORKER.md).
- **What agents are told:** [Agent Kit](AGENT_KIT.md).
- **What goes into an export:** [Export and packaging](export/EXPORT_AND_PACKAGING.md).
- **Building and shipping the program:** [Editor build and distribution](BUILD_AND_DISTRIBUTION.md).

## How it works

1. `main()` in `native_cli.cpp` handles the private entry points (`__editor-native`, `__editor-export`,
   `__render-preparation`, `__review-preparation`, `__verify-review-page`, `__daemon-*`). Everything else
   is a public command.
2. `parse()` reads the global options. `known_command()` accepts only paths listed in `native_cli_help.txt`.
3. `run()` decides where the command runs. Short Project reads and edits go to the **owner**, a daemon process
   that keeps one Project open. Shader, Test, export and ComfyUI jobs go to a **disposable worker** with a
   pinned copy. The rest runs in the calling process, as does everything with `--no-daemon`.
4. Project work is a JSON request with an `action`, handled by `execute_native_project_command()`. It opens
   the Project through `ProjectSession` in `tools/project_authoring/`.
5. `emit()` prints either text or one JSON object.

The editor runs the same program for exports and native tools. It never shares the daemon's open Project; the
two meet through files on disk.

A second program, `noveltea-engine-worker`, contains the engine. It draws `render`, `capture` and `review`
frames and runs UI Tests.

## Main files

In `tools/editor_tool/`:

- `native_cli.cpp`: arguments, routing, most commands, private editor operations
- `native_cli_help.txt`: the public command list
- `native_cli_daemon.cpp`: daemon client, owner and disposable worker
- `tooling_daemon_broker.cpp`: broker, queues, snapshots, watching files
- `tooling_native_project_commands.cpp`: Project actions
- `tooling_native_project_{entity,asset,localization,fmt,bundle}.cpp`: the work of each action
- `tooling_native_project_{validation,downstream_validation,shader_validation}.cpp`: `validate`
- `native_cli_working_view.hpp`: `validate --working`
- `native_working_validation_worker.cpp`: checks unsaved editor changes for the editor
- `headless_presentation_runtime.cpp`: Stage and movie playheads for both [Test runners](../engine/TEST.md#playback)
- `native_cli_render*`, `native_cli_review*`, `native_cli_capture_contract.hpp`, `engine_worker_render.cpp`: `render`, `capture`, `review`
- `native_cli_speech.cpp`: `speech`, which works on saved files without the daemon or the engine
- `native_cli_platform*.cpp`: Player templates and platform export
- `native_cli_comfyui*.cpp`, `native_cli_agent.cpp`, `native_cli_media.cpp`: those commands
- `shader_compiler.cpp`, `font_coverage_tool.cpp`, `tooling_runtime_cache.cpp`: shared tools

In `tools/narrative/`: `catalog.cpp` reads a Story, `progression.cpp` finds reachable Events, and the other
files are named after their report.

## Common changes

### Add a command

1. Add it to `native_cli_help.txt`. Without that line it is an unknown command.
2. Handle it in `run()`. Return through `emit()`, `usage()` or `failure()`.
3. For Project work, add an `action` to `execute_native_project_command()` and write through the existing
   transactions. If it can write, also add it to `mutating_request()` there.
4. If it should use the daemon, add it to `owner_command` or `disposable_kind` in `run()`. If it writes, also
   add it to `mutation`, or a lost reply could run it twice.
5. Name its test in `editor/scripts/certify-native-cli-inventory.mjs`, which also lists the actions.
6. Update [CLI commands](CLI_COMMANDS.md), and the [Agent Kit](AGENT_KIT.md) if agents should use it.

### Change a validation check

1. Rules about records belong in `tools/project_authoring/`. Checks on files, fonts, shaders and the compiled
   Project are in `tooling_native_project_downstream_validation.cpp`.
2. Decide which inputs can change the result, and make its reuse depend on exactly those. Follow
   [reusing validation](CLI_DAEMON.md#reusing-validation).
3. Check saved Projects, `--working`, `--no-daemon`, and a second run with a warm owner.

### Change daemon behavior

1. Read [CLI daemon](CLI_DAEMON.md).
2. Queues, limits and process lifetime are in `tooling_daemon_broker.cpp`. What a worker does with a request
   is in `native_cli_daemon.cpp`.
3. Test in `tests/tooling/daemon_broker_tests.cpp` and `tests/native_cli/daemon_owner.py`.

### Add a `render` or `capture` subject or option

Follow [CLI rendering](CLI_RENDERING.md#how-it-is-built).
`render material <id> --prewarm <steps>` captures a Simulation or Particle Material via the native
focused preview rig. Stage and Room renders use each Surface or Particle Emitter's authored prewarm
count.

### Change a narrative report

Edit the report in `tools/narrative/`, and the compact and `--detail` output in
`native_cli_narrative_report.cpp`. For new Story fields, first
[update the contract](NARRATIVE_CLI.md#updating-the-story-contract).

## Rules

- With `--json`, print exactly one JSON object on stdout and nothing on stderr. Only `shaderc` and `texturec`
  are exempt.
- Never repeat a mutation after it was sent to the daemon.
- `--no-daemon` gives the same result. The daemon is only faster.
- Never publish output for sources that changed meanwhile.
- Size, time or a watcher event never replaces the exact check before publishing.
- Change the command list and its inventory check together.
- The program needs no Node and no JavaScript engine. It does not link the renderer; graphics stay in the
  engine worker.
- Narrative commands never write, and never show anything from `.story-inbox/`.

## Testing

Build `noveltea-native-cli`, then run the cases you touched:

- `ctest --test-dir build/linux-debug -R '^native_cli_'`: the public command, from
  [`tests/native_cli/`](../../tests/native_cli/README.md)
- `noveltea_daemon_tests`: broker, frames, snapshots
- `noveltea_tooling_tests`: saved Project validation
- `node editor/scripts/certify-native-cli-inventory.mjs --source-only`: command list

`pnpm -C editor run noveltea:build` makes the installed program in `build/cli/`, and
`pnpm -C editor run noveltea:certify` checks it. The second needs the native editor addon
(`NOVELTEA_AUTHORING_NODE_ADDON`). `--cli-only` skips the editor part and does not replace the full check.

## Read more

- [CLI commands](CLI_COMMANDS.md): output, exit codes, behavior of each command
- [CLI daemon](CLI_DAEMON.md): processes, requests, reuse of validation
- [CLI rendering](CLI_RENDERING.md): subjects, Continuous Capture, limits, drivers
- [Narrative CLI](NARRATIVE_CLI.md): Story reports
- [ComfyUI workflows](comfyui/WORKFLOW_IMPORT.md), [Video preparation and FFmpeg](MEDIA_TOOLS.md)

<!-- not-in-repo: build/linux-debug build/cli -->
