# CLI Commands

Behavior of the public `noveltea` commands that the help text does not show. The command and option list is
`noveltea --help`, embedded from `tools/editor_tool/native_cli_help.txt`. A command path before `--help`
narrows it, as in `noveltea platform template --help`.

Rendering (`render`, `capture` and `review`) has [its own reference](CLI_RENDERING.md), and so does [narrative](NARRATIVE_CLI.md).
`capture model` and `review` are the only Project commands that also work without one, on [local files](CLI_RENDERING.md#local-files) (`.vrm`, `.vrma`, audio, viseme-track JSON and motion-track YAML). `capture stage` runs against a saved Project and also accepts local scratch files for `--vrma`, `--audio`, `--viseme-track` and `--motion-track`.
`review` accepts one or more avatars; in a batch it writes each avatar to its own subfolder, adds a side-by-side top-level `index.html`, continues past individual avatar failures, and lists every avatar's result and folder in `--json` output.

## Finding the Project

`--project` names the Project folder. Otherwise the CLI walks up from the current folder to the first
`project.yaml`. If that file is malformed or has the wrong identity or version, the command fails there. It
does not continue to a parent folder.

Ordinary changes are made by editing the YAML, Lua, RML and RCSS files directly. Do not add commands that
only set a field. The CLI is for work that needs the whole Project, a transaction or a native tool.

## Output

With `--json`, a command prints one compact JSON object and a line feed on stdout and nothing on stderr,
whether it succeeds or fails. The object always has `success`, `exitCode` and `diagnostics`.

| Exit code | Meaning |
| --- | --- |
| 0 | Success |
| 2 | Wrong usage |
| 3 | Project not found or not readable |
| 4 | Authoring errors, or a check before the work failed |
| 5 | Conflict or failed write |
| 6 | Native tool, shader, font coverage or Test failure |
| 70 | Internal error |
| 130 | Interrupted |

If `validate` finds several kinds of problem, it uses the first match in the order 70, 5, 3, 6, 4.

`shaderc` and `texturec` are the exception. Every argument after either name goes to the embedded tool
unchanged, including `--help` and `--json`, and the tool's own output and exit code come back. Put NovelTea
options before the name.

## Writing

Commands that write Project files use the same transactions as the editor: a Project lock, exact expected
revisions, and all files or none. A stale or concurrent change fails instead of overwriting. If an
interrupted transaction needs recovery, `--dry-run` fails too, because it must not write.

The CLI does not need the editor. An open editor sees the saved result as an
[external change](project/PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md).

## Validation

`validate` checks structure, references, localization and static rules, then portable sources, notices, Drop
Surface masks, fonts, Materials, shaders and the Compiled Project. It does not run Lua, so a valid Project
can still fail at runtime. A Project without an entrypoint skips only the Compiled Project check and reports
`COMPILER_ENTRYPOINT_REQUIRED`.

`validate --working` checks the editor's unsaved state instead, without opening the editor or changing a
file. The editor must first have written its working files. The command verifies them against the saved
sources, combines both in a temporary view (`native_cli_working_view.hpp`) and runs the normal checks.
Diagnostics point to `.noveltea/editor/working/files/`. Input that cannot be written as source yet, or
working files that are missing, damaged, unsafe or out of date, is an error (`WORKING_SOURCE_*`), never a
clean result.

## Projects

- `project create` needs a path that does not exist. It builds and checks the Project beside the target,
  then moves it into place. The editor uses the same code. Run `agent sync` afterwards.
- `project export` writes an `.ntproject` file: the canonical sources, referenced Asset files and
  `workflows/`. It leaves out `.noveltea/`, `dist/`, version control files, `.gitignore`, agent files and
  anything else outside the Project contract. It fails if the target exists or the sources change meanwhile.
- `project import` checks the whole bundle, including paths, sizes and hashes, before the new folder appears.
  Only the current bundle format is accepted. `.ntproject` holds editable sources; a Runtime Package
  (`.ntpkg`) is something else.
- `agent sync` is described in [Agent Kit](AGENT_KIT.md).

`repair project` prepares a damaged Project for an agent to fix. It writes the Agent Kit, NovelTea's block in
`AGENTS.md` and a missing `.gitignore`. It never changes authored files and does not migrate anything. A
folder with only an unrecognizable `project.yaml` needs `--confirm-weak`; a folder with no sign of a Project
is always refused. `agent sync` and `validate` never accept such folders.

## Records and Assets

- `entity inspect` prints one record with all defaults filled in. `--provenance` marks each value as
  `explicit` or `default`.
- `entity rename` rewrites references in records and known Lua calls, which the editor's rename does not do for Lua. See
  [References in Lua](project/AUTHORING_DEPENDENCY_GRAPH.md#references-in-lua-rml-and-rcss) for when it stops. Old IDs
  in YAML comments are only reported. Renaming an Audio Asset or Dialogue also updates its
  [speech timing](../engine/ASSET.md#speech-timing). There is no command to rename a Line or cue.
- `fmt --strip-defaults` removes values that equal their default, except annotated ones. It proves that the
  meaning is unchanged before writing. `fmt --check` only reports.
- `asset import` registers a file that is already under `assets/` in place and copies any other file there.
  Importing a registered file again returns the existing Asset. Fonts, audio and video are test-decoded
  first, also with `--dry-run`.
- `asset audit` lists files without an Asset record. It reads only Asset records and the folder, so errors
  elsewhere in the Project do not block it, and it decodes nothing.
- `stage import-gltf` creates an ordinary editable World Stage from an imported Model. Get node, scene and
  clip numbers and the `sourceRevision` from `asset inspect`. Choosing by number needs `--source-revision`,
  so a changed file cannot silently select something else. An animation split by the selection must be
  accepted with `--exclude-clip`. An existing Stage is never replaced or regenerated.

## Localization

Validation, preview and watching files never write localization tracking. After changing managed text in Lua
or RML by hand, run `localization sync`, then `validate`.

- `sync` keeps, adds and updates Message IDs found in Lua and RML when the match is certain. Ambiguous cases
  are left for `reconcile`.
- `reconcile` prints a plan. `reconcile --apply` reads one JSON object from stdin with
  `expectedWorkspaceRevision`, `expectedFingerprint` and `resolutions`, which maps each occurrence to an
  earlier Message ID or `"new"`. An earlier ID can be used once. A stale plan is refused.
- `accept` marks translations as current for the present source text. It changes neither the text nor its
  review state.
- `review` marks current, valid translations as reviewed. If one of them is missing, outdated or invalid,
  nothing is written.

Storage is described in [Project workspace format](project/PROJECT_WORKSPACE_FORMAT.md).

## Speech timing

These commands read and write the [Speech Sidecar](../engine/ASSET.md#speech-timing) of one Audio Asset, and need
the pinned FFmpeg to decode the recording. They exchange exactly the JSON that is stored in the Project.

- `speech export` prints the sidecar, or an empty one with the recording's fingerprint and length. With `--json`,
  `tracks` lists every matching Voice Cue text with its status, fingerprints and displayed units, which is what an
  outside tool needs to write a track, and `visemes` gives the state of the Viseme Track.
- `speech import` replaces the sidecar with a file, or with stdin for `-`. It refuses another recording, a wrong
  length and tracks that do not fit the Project. Stale tracks are accepted with a warning.
- `speech generate` drafts timing for the Voice Cues whose text has the recording's language, and for declared
  language pairs. Locked markers of a current track stay exactly as they are. `--dialogue`, `--line`, `--cue` and
  `--locale` narrow the choice.
- `speech generate-visemes` drafts the [Viseme Track](../engine/ASSET.md#visemes) from the sound and needs no
  Voice Cue. It keeps locked keyframes and all timing tracks, including stale ones.
- `speech import --visemes` takes only the `visemeTrack` of the file and keeps the stored timing. Use it for a
  tool that knows nothing about text.
- `speech validate` checks one sidecar or all of them, including the real length of each recording.
- The writing commands stop if they would remove a track or change a locked marker or keyframe. `--replace` allows it. The
  first write also sets `speechSidecar` on the Asset, in the same transaction.

## Tests

`test run`, `test run-spec` and `test run-ui-spec` succeed only when the Test passes. A failed Test gives exit
code 6 and `native.test.failed`, with the full report in `native.report`. `native.ok` only says that a report
was produced. Warnings do not fail a Test, and an expected diagnostic never hides a runtime error. The two
`-spec` commands read one JSON value from stdin, at most 8 MiB. See
[authored Tests](../../editor/agent-kit/guides/authored-tests.md).

## Export

`package export` writes a Runtime Package. `platform export` also needs an installed Player template that
supports the features the Project uses. See
[Export and packaging](export/EXPORT_AND_PACKAGING.md).

## Media tools

`media-tool check` reports the private FFmpeg and exits with 6 if it is unusable. `NOVELTEA_FFMPEG` selects
another build by absolute path. See [Video preparation and FFmpeg](MEDIA_TOOLS.md).

## ComfyUI

Selection, inputs, outputs and publication are in [ComfyUI workflows](comfyui/WORKFLOW_IMPORT.md). The editor
has its own runner in `editor/src/main/services/comfyui-run-service.ts`, so a change here may be needed there too. In short:

- A workflow comes from an explicit ID or from `--type` and the configured default. The CLI never guesses.
- Local images are uploaded only to an `http://` server given as a literal loopback address. `localhost` is
  refused.
- Nothing is published until every output was downloaded and checked. `--force` replaces only files named
  with `--output`, never Assets.
- Ctrl-C removes only the prompt of this run from the server's queue.
- `--server` applies to one run. `NOVELTEA_USER_CONFIG_ROOT` moves the user configuration, for tests.
