# NovelTea CLI

> **Current architecture (#551):** The installed `noveltea` CLI is a direct
> C++ executable. ScriptC, QuickJS, the embedded TypeScript island, and the
> scripting host/FFI bridge have been retired. The editor still uses TypeScript
> and build-time Zod schemas; authoring, broker owners and disposable CLI
> workers execute native commands. The earlier candidate and ScriptC runtime
> records are in the [migration archive](../archive/reports/NATIVE_CLI_CUTOVER_HISTORY.md).

NovelTea ships one public headless executable: `noveltea`. It is a natively
compiled C++ binary including Project authoring, daemon, shader, package,
platform, Agent Kit, ComfyUI and Test command families. Global options such as
`--json`, `--no-daemon`, and `--project <directory>` are accepted before,
between, or after the command arguments (for example,
`noveltea narrative validate story --json`). `--help` also accepts a group or
command prefix in any non-raw position (for example, `noveltea narrative --help`,
`noveltea platform template --help`, or `noveltea --help narrative validate`) to
print scoped usage, matching commands, and global options in plain text or
`--json` mode; `--version` still rejects command paths. `--version --json` includes
the configured `buildIdentity`. Raw
`shaderc`/`texturec` continue forwarding trailing `--help` directly to the
embedded tool. The editor invokes
this installed binary for headless operations. The old
`noveltea-editor-tool`, ScriptC host and separately distributed bgfx
`shaderc` executable are retired.

`noveltea validate` checks declared Stage and Composition records and their
dependencies, including Composition cycles. `noveltea fmt` uses the same
tracked-source contract. `noveltea package export` can compile and package a
`world-3d` Stage and its assets in the headless CLI. Playable platform export
also needs an installed template whose `compiledFeatures` include the
project's required features.

## Current direct-C++ release and verification (#551)

Use `pnpm -C editor run noveltea:build` to build the native CLI for the
host, producing `build/cli/linux/noveltea`, `build/cli/windows/noveltea.exe`
or `build/cli/macos/noveltea`. The distribution includes its private engine worker, assets,
private FFmpeg tools and an SHA-256 build proof. Installed production checks
run through `pnpm -C editor run noveltea:certify`, including relocation,
CLI JSON/exit-code goldens, daemon/worker lifecycle, ComfyUI, platform,
package, and cross-system authoring assertions. Electron emitted-module
provenance is checked separately. The Node `noveltea-native.ts` entrypoint
is a development-only forwarder to an installed, authenticated C++ binary.
Neither the public CLI nor resident workers require Node at runtime.
Editor-only native tooling calls use the same installed executable through
the private `__editor-native <operation>` entry point: bounded JSON stdin,
native operation dispatch and JSON stdout. This is not part of the
public CLI inventory and does not start a ScriptC host or JavaScript runtime.

## Completed migration history

The pre-#551 direct-C++ candidate, partial compiler parity, native mutation trials,
ScriptC/QuickJS cutover gates, and dated certification notes are preserved in the
[Native CLI cutover archive](../archive/reports/NATIVE_CLI_CUTOVER_HISTORY.md).
Those candidate-only switches and historical acceptance states are not supported
production operation. The current public command contract is verified by
`node editor/scripts/certify-native-cli-inventory.mjs`, sourcing the canonical C++ help
contract at `tools/editor_tool/native_cli_help.txt`. Editor checks and CLI builds run
the source-only inventory preflight before native compilation; pass the installed
CLI path to additionally verify its embedded help. The obsolete `editor/src/cli`
TypeScript command engine and its differential CI oracle are retired; Electron
TypeScript UI and build-time Agent Kit/schema generation remain supported. Production qualification
runs `pnpm -C editor run noveltea:certify` with the real native authoring addon.

## Standalone narrative catalogs

`noveltea [--json] narrative validate <catalog-root> [--base <commit>]` reads a canonical Story
Markdown root without Project discovery, compilation, daemon or file mutation.
It emits source-located structural diagnostics and bounded narrative coverage;
structural success does not prove completeness, engine behavior, or revision
authorization. With an explicit verified `--base`, the native CLI additionally reports
Git-backed protected-decision changes and conservative relationship impact;
these findings cannot certify human permission. Add `--readiness` for a compact
report with both whole-Story views and any requested Milestone cluster minima. Use
`--full` for full records and witnesses. See [Narrative CLI](NARRATIVE_CLI.md) for the command, report,
upstream contract ownership, partial/unverified semantics and refresh procedure.

`noveltea [--json] narrative context <catalog-root> --kind <task-kind>
[--id <typed-id>]... [--position <narrative-position-id>] [--scope focused|related]`
returns a deterministic, status-aware Context Manifest containing prioritized
Markdown paths, source fingerprints and typed relationship evidence, not narrative
prose. Only `--kind review` may omit both ID and position for a bounded whole-Story manifest.
See [Narrative CLI](NARRATIVE_CLI.md#task-scoped-context-manifest).

The read-only `narrative readiness` CLI reports status-scoped minimum requirements
and bounded Milestone handoff clusters. A `passed` minimum does not establish
creative quality, VN production feasibility, asset availability, or engine
playability. See [Narrative CLI](NARRATIVE_CLI.md#native-narrative-readiness-and-milestone-handoff).

`noveltea [--json] narrative metrics <catalog-root> [--full]` reports read-only,
source-revision-bound Creative Direction targets, per-Milestone Narrative and
Exploration estimates, route-specific ranges, distinct Authored Content/artwork
footprints, and production-budget findings without a Project or runtime package.
Missing estimates remain unknown rather than zero. The default is planning-sized JSON
without route enumeration, per-file source revisions, or detailed budget findings.
See [Narrative CLI](NARRATIVE_CLI.md#read-only-story-planning-metrics).

## Private media-tool diagnosis

`noveltea [--json] media-tool check` checks the installation-relative private FFmpeg tool without
loading a Project. It reports executable, version, bundled/external selection, and release; installation
or capability failures return exit code 6 (`media.tool`). An absolute `NOVELTEA_FFMPEG` override
selects an external developer/distro build explicitly. See [Media Tools](MEDIA_TOOLS.md) for pin,
configuration, packaging, and shared Editor/headless invocation ownership. This command does not
add video playback or a Project media-transcoding policy.

Strict non-Asset authoring records may contain optional `narrativeRefs` arrays of
typed canonical Story IDs, as can nested Scene Events, Dialogue blocks/segments/edges
and Interaction rules. These author-only references persist in YAML and portable
exports, but have no runtime effect and do not require a Story root. See
[Project narrative traceability](../engine/PROJECT.md#optional-narrative-traceability-529).

## Static rendering (Linux, Windows and macOS)

See the [Linux focused rendering qualification ledger](../architecture/certifications/cli-focused-rendering.md)
for the installed-archive gates and current certification status.

```sh
noveltea render status --backend software --json
noveltea render stage layered --output /tmp/stage.png --width 1280 --json
noveltea render composition tile --output /tmp/composition.png --json
noveltea render animation custom-board-loop --output /tmp/animation.png --motion rest --json
noveltea render layout effects-panel --output /tmp/layout.png --json
noveltea render room hall --output /tmp/room.png --time-ms 250 --json
noveltea render material brushed-metal --output /tmp/material.png --shape plane --json
```

The status probe initializes OpenGL (Linux/Windows) or Metal (macOS) and performs an offscreen readback without a
Project. Stage rendering uses saved source, the authored camera outputs and a
fixed sample time (default 0 ms). Use `--camera <authored-node-path>` to select one
unique viewport camera output, `--time-ms <0..86400000>` to sample motion,
`--locale <declared-locale>` to select the locale, and `--width` or `--height`
to fit the reference aspect ratio (both are maximum bounds). The default size is
the Project reference resolution. Maximum output is 8192 per axis and 16,777,216
pixels; use explicit smaller bounds for larger authored reference resolutions.
Integral Layout initialization is allowed with a shared restricted Lua
budget; gameplay progression, simulated input, and frame callbacks are not.
This is not a gameplay screenshot or a whole-Project validation.

Composition rendering uses the existing Composition Contract and a detached
synthetic Stage. The default space is Canvas2D; select World3D with
`--space world-3d`. Supply optional typed overrides in a UTF-8 JSON object
with `--inputs <file.json>`; omitted inputs retain their authored defaults.
Resource-valued overrides use the authored reference form, for example
`{"image":{"$ref":{"collection":"assets","id":"green"}}}`. Canvas2D
framing fits sampled visual bounds with a 1.2 margin. Empty geometry uses
the reference canvas. Animation rendering instead fits the authored Animation
canvas and selects the authored default motion unless `--motion <id>` is
specified. These subjects accept the common options but not `--camera`.

Layout rendering uses the Project reference viewport and the existing document
or fragment host, with declared Layout Contract defaults. Dedicated Lua,
embedded RML Lua and initial load events are admitted only under the restricted
initialization profile. There is no gameplay, input simulation or frame-event
execution; shader and UI clocks use the requested fixed sample time.

Room rendering resolves the isolated initial declared world using the native
Room resolver, including pure Conditions and Room resolve hooks. It renders
the authored ordered Stage mounts or the implicit Room Canvas, and admits
authored Layouts without the unrelated built-in gameplay HUD. It never enters
a gameplay Room or runs lifecycle programs. The query world retains declared
properties, traits, inventories, features and locations independently of the
visual resources needed by the selected Room. Unrelated Room and entity
presentation is not a mandatory resource dependency. Room accepts the common
render options, not state overrides or camera selection.

The selected locale applies to localized Asset realizations and managed
Messages in integral Layout documents, with the declared font stack.
Video-backed Stage Animations use the native prepared VP9/alpha representation;
cold preparation needs pinned FFmpeg, while a verified warm media cache does not.

`--backend auto|hardware|software` defaults to auto. On Linux, auto may retry
once with software OpenGL after graphics initialization failure. On Windows,
rendering requires a compatible installed OpenGL driver in a supported desktop
session. WGL uses a bgfx-owned hidden dummy HWND, without initializing SDL
video, presenting a visible window, or enabling audio. Windows software
rendering requires an explicitly trusted compatible worker-local Mesa WGL
driver: place its `opengl32.dll` and `libgallium_wgl.dll` beside the private
engine worker in a disposable or user-managed installation and set
`NOVELTEA_RENDER_WINDOWS_SOFTWARE=1` for the render invocation. The worker
requires actual llvmpipe identity and the admitted modules; Windows auto does
not search for or switch drivers, and explicit hardware rejects software.
NovelTea does not bundle Mesa or claim support in Windows Session 0 or
noninteractive services. Windows native qualification is tracked in #738.
On macOS arm64 (macOS 14 or later), the worker uses bgfx Metal without an SDL
video window, CAMetalLayer, presentation or audio. There is no admitted CPU
Metal renderer: software requests return code 6 and auto never retries.
Hardware requires an identified, GPU-family-capable Metal device; a paravirtual
device can qualify for rendering but does not prove physical GPU ownership.
macOS native qualification is tracked in #739.
`--timeout-ms` defaults to 120000 and applies to preparation, rendering, and
publication. OS filesystem calls that stall in uninterruptible I/O may outlast the deadline. No daemon or Xvfb is required. Unsupported platforms return code 6.

Output must be a .png path in an existing non-symlink directory, outside
authored source/cache paths. A prior output is preserved on failure.
Exclude concurrent writers to admitted sources and the output directory during
final reproof and publication: atomic replacement is not a conditional
filesystem transaction. See the [render contract](../rendering/plans/CLI_RENDERING_PLAN.md).
JSON returns `renderStatus` for the status probe and `render` only after
successful PNG publication (absolute output path, source SHA-256 revision,
dimensions, sample time, locale, backend, actual vendor, device, version and
acceleration). Metal reports its supported GPU family as the version rather than
an OpenGL-style driver version. Exit codes: 2 usage,
3 Workspace discovery, 4 admission, 5 source drift/publication, 6 unavailable
or timeout, 70 invalid worker response/internal invariant, 130 interruption.

## Project discovery and direct editing

A project is identified by its root directory and `<project-root>/project.yaml`. Use `--project <project-directory>` to select a project explicitly. Without it, the CLI walks upward from the current directory and stops at the first `project.yaml`. A malformed NovelTea manifest, wrong workspace identity, or unsupported workspace version is a terminal discovery error at that directory; discovery does not fall through to a parent project or accept a retired monolithic project file.

Ordinary authoring is file-first: edit tracked YAML, Lua, RML, and RCSS directly. After direct edits to managed localizable Lua/RML source, run `noveltea localization sync` to materialize only deterministic Message-tracking changes, then run `noveltea validate`. Passive validation, source analysis, preview, and editor watching never write localization tracking. Do not route ordinary field changes through invented setter commands. The CLI owns operations that need project-wide semantics, transactions, native tooling, or reproducible automation.

## Public command surface

The `fmt --strip-defaults` option compacts declared omission defaults in
records (including Layout metadata other than its required source selectors) and in eligible Project manifest,
editor organization, and localization owners while preserving annotated
explicit values. `--check` reports opportunities without writing; the
native authoring validates semantic equivalence before any commit.
`entity inspect --provenance` distinguishes omitted and explicitly authored
empty collections as well as scalar shorthand and nested fields. Entity
renames return informational diagnostics for surviving distinct-token mentions
of the old ID in YAML comments, without modifying or blocking on the prose.
Successful editor structural saves also present those informational notices.
Test Step inputs and active payload identifiers must be explicitly authored;
the generated source schema encodes the same conditional requirements as YAML
admission, rather than editor-only placeholder defaults. Choosing Keep retains
annotations on changed default-valued Layout, manifest, and tracked-editor fields.

Core authoring commands are:

```text
noveltea project create <directory> --name <project-name>
noveltea project export --output <bundle.ntproject>
noveltea project import <bundle.ntproject> <destination-directory>
noveltea validate
noveltea narrative validate <catalog-root> [--base <verified-commit>]
                           [--full] [--position <narrative-position-id>]...
noveltea narrative metrics <catalog-root> [--full]
noveltea narrative context <catalog-root> --kind dialogue --id <event-id> [--position <position-id>]
noveltea narrative readiness <catalog-root> [--stage interactive] [--view design|approved]
                           [--milestone <milestone-id>]...
noveltea entity inspect <collection> <id> [--provenance]
noveltea fmt [<tracked-yaml-path>] [--check] [--strip-defaults]
noveltea localization sync [--dry-run]
noveltea localization reconcile [--apply]
noveltea localization view <locale> [--status <missing|current|outdated|needs-review|reviewed|human|ai|imported|unknown|attention>]
noveltea localization accept <locale> <message-id>... [--dry-run]
noveltea localization review <locale> <message-id>... [--dry-run]
noveltea usages <collection> <id>
noveltea asset audit
noveltea asset import <path>... [--dry-run]
noveltea stage import-gltf <asset-id> <stage-id> [--mode top-level|whole-scene|selected] [--scene <name> | --scene-index <index>] [--node <index>]... [--exclude-clip <index>]... [--source-revision <hash>] [--camera <node-index>] [--no-cameras] [--no-default-lights] [--dry-run]
noveltea entity create <collection> <id> [--dry-run]
noveltea entity rename <collection> <old-id> <new-id> [--dry-run] [--allow-possible-source-references]
noveltea entity delete <collection> <id> [--dry-run] [--force] [--allow-possible-source-references]
noveltea agent sync [--fix]
noveltea repair project [<directory>] [--confirm-weak]
```

`repair project` is an explicit **Project Candidate** preparation command, not
normal Project admission or migration. Select a candidate with `--project
<directory>` or the positional `<directory>`; without either, the CLI walks up
from the current directory until it finds *strong* NovelTea evidence. It does
not run workspace preflight and can prepare a missing, malformed or unsupported
`project.yaml`. Evidence is strong when a recognizable workspace-schema
discriminator, an authentic managed `AGENTS.md` bootstrap, or two independently
recognizable canonical source files are present. Repair recognizes canonical
sparse records from all workspace collections, including Layout metadata at
`records/layouts/<id>/layout.yaml`. Record IDs must match their owning file or
Layout directory. A lone unrecognizable
`project.yaml` is weak evidence: choose the directory explicitly and supply
`--confirm-weak` after inspecting the candidate; otherwise preparation exits 4
without writing. A directory without evidence cannot be prepared, even with
the flag. The JSON envelope reports `candidateRecognition`,
`candidateEvidence`, and (on weak authorization failure) `requiresConfirmation`.

Preparation refreshes the exact embedded `.noveltea/agent/` content, updates
only NovelTea's managed `AGENTS.md` block, and creates `.gitignore` only if
absent. It never creates or changes authored Project manifests or other sources.
Existing custom agent instructions are preserved; malformed/duplicate managed
markers require manual repair. Unexpected non-file targets, including symlinks
at NovelTea-owned output paths, fail instead of following them. Other symlinks
elsewhere in a candidate do not prevent preparation. Existing custom
`.gitignore` files are never rewritten (missing rules produce a warning).
For a newer-than-supported workspace version, preparation emits a warning:
generated guidance describes the installed current format, and `validate` may
not work until the user repairs/migrates the source. Neither `agent sync` nor
`validate` acquires this relaxed candidate admission behavior.

`project create` accepts a new destination path that does not exist, including paths containing spaces, and rejects every existing file, directory, or symlink. It assembles and validates the complete initial workspace in a sibling staging directory before atomic activation. The editor uses the same creation service and project defaults. Creation does not generate `.noveltea/agent/`; run `agent sync` afterward.

`project export` writes the current portable editable-Project artifact, `.ntproject`. The bundle is a deterministic ZIP with the current `noveltea.project.bundle` version-1 manifest, the canonical Project Workspace files, referenced Asset source bytes, and Project-owned `workflows/` files. It deliberately excludes `.noveltea/`, `dist/`, VCS metadata, `.gitignore`, agent bootstrap files, local/session state, transaction state, caches, and other files outside the current Project authoring contract. Export refuses an existing destination and fails if captured canonical source changes while the bundle is being prepared.

`project import` accepts only the current `.ntproject` contract and requires a destination that does not exist. The importer verifies the ZIP structure, safe normalized UTF-8 paths, regular-file entries, CRCs, manifest identity/version, exact sorted inventory, byte sizes, SHA-256 hashes, and the contained current Project Workspace before atomically activating the destination. Files outside the reconstructed Project-owned authoring inventory are rejected even when declared by the bundle manifest. The imported directory then opens and validates as an ordinary Project Workspace. `.ntproject` is editable-source transport only; Runtime Package `.ntpkg` behavior and contents are unchanged and remain runtime-only.

`entity inspect <collection> <id>` reads one effective record from the admitted Project snapshot and prints the expanded normalized record without writing files. Its `--json` response includes `collection`, `id`, and `record`; `--provenance` additionally includes a parallel nested `provenance` tree. A leaf marked `explicit` occurs in the authored source; `default` means that it was supplied by the source codec/schema. A source shorthand reference is represented as an `explicit` `$ref` in provenance and as the canonical typed reference in the effective record. Missing IDs and unknown collections fail instead of generating placeholder records. Inspection does not dump the Project or materialize expanded YAML.

`localization sync` is the explicit mutation boundary for durable local Message identity discovered in free-form Lua and RML. Structured schema-owned Messages use their semantic owner/field identity directly and need no free-form occurrence sidecar. Sync preserves an existing ID only for deterministic one-to-one matches, assigns IDs to definitely new managed occurrences, updates compact source/structural/anchor fingerprints plus the managed occurrence source/guidance snapshot, and leaves ambiguous duplicate/many-to-many cases unresolved for reconciliation instead of guessing. `--dry-run` reports the same deterministic plan without writing tracked files.

`localization reconcile` is read-only by default and emits a deterministic reconciliation plan. The plan includes the expected Project workspace revision, a source/tracking fingerprint, ambiguity groups, current occurrences, recoverable prior/orphaned Messages, and whether valuable work requires an explicit choice. `localization reconcile --apply` reads one JSON object from stdin containing `expectedWorkspaceRevision`, `expectedFingerprint`, and a `resolutions` object mapping current occurrence IDs to either a prior Message ID or `"new"`. A prior Message ID can be used at most once, so direct-file duplication can never silently share a local Message identity. Valueless weak matches and many-to-many ambiguity default to independent new identities; valuable abandoned work moves to `orphanedMessages` and leaves live target locale chunks, while valueless stale bookkeeping is removed. Relinking an Orphaned Message restores its target translation/review/provenance work. Apply refuses stale plans and commits through the normal Project Workspace transaction writer.

`localization view` joins canonical source and one target locale into a work queue suitable for humans or agents. Each row reports source/guidance/usages, target content, Current/Outdated/Missing freshness, Human/AI/Imported/Unknown origin, Needs review/Reviewed state, optional provider/model provenance, and derived presentation/guidance attention. `--status` filters the joined view without changing canonical storage. `localization accept` advances the stored semantic source fingerprint for selected existing targets without changing their text, origin, or review state. `localization review` marks selected Current, structurally valid targets human-reviewed; Missing, Outdated, and invalid targets are rejected, and a failed bulk review writes nothing. Both mutations support `--dry-run` and use the normal Project Workspace transaction boundary.

`asset import` accepts one or more files. Files already under the Project `assets/` directory are registered in place; other files are copied into the normal kind-specific Asset directory. Re-importing an already registered Project Asset path returns the existing Asset instead of creating a duplicate. Font imports are validated through the same native FreeType face/glyph inspector used by the editor; invalid fonts fail before the Project transaction, including with `--dry-run`. `--json` returns the Asset ID and source path plus image metadata when applicable. `asset audit` lists files under `assets/` that do not have Asset records. It uses the CLI's scoped read-only Project-preparation contract: only the current Project identity, Asset records and declared source routing, and the `assets/` filesystem inventory are loaded and validated. Malformed unrelated authoring domains therefore do not block an Asset audit, while current workspace identity, pending-transaction safety, Asset schema/path validity, and filesystem containment remain enforced. The inventory root must resolve inside the Project, directory cycles are rejected, and declared Asset source paths are checked for Project containment even outside the conventional `assets/` tree.

`stage import-gltf` creates an ordinary editable 3D World Stage referencing an
existing Model Asset. Use `asset import` first, then `asset inspect` to inspect
scene names, node and clip indices (zero-based positions in the metadata
arrays), and the Model's `sourceRevision`. Top-level objects are the default;
`--mode whole-scene` creates a single Model occurrence and `--mode selected`
takes one or more `--node` values. A multi-scene asset without a default needs
an explicit `--scene` or `--scene-index`. For unnamed or duplicate scene names,
use `--scene-index` with `--source-revision` (required even for a dry run).
The generated Stage pins its ordinal selector to that revision so a re-export
cannot silently change the selected scene. If a selected subtree splits an animation, explicitly
accept the omission with `--exclude-clip`. Commit requests with node, clip, or
camera indices require `--source-revision` from inspection. The first imported
camera is primary unless `--camera` selects another; `--no-cameras` generates
a framing camera. All import modes seed the same editable hemisphere and
directional lights as a new 3D World Stage; use `--no-default-lights` to leave
the Stage unlit. `--dry-run --json` returns the proposed Stage, bindings,
revision and warnings without writing records. The operation refuses existing
Stage IDs and does not regenerate Stages on later Model re-exports.

CLI audio/video imports also validate via the private FFmpeg binary already distributed alongside
the standalone CLI. Both normal imports and `--dry-run` require one successfully decoded audio
block or video frame; the probe has a bounded timeout and does not transcode the entire source.
Routine `asset audit` remains a filesystem inventory without decoder work.

ComfyUI workflow discovery is available headlessly:

```text
noveltea comfyui status [--server <url>]
noveltea comfyui workflows [--all]
noveltea comfyui workflows <id>
noveltea comfyui verify [<id>] [--server <url>]
noveltea comfyui run [<workflow-id> | --type <classification>] [--input <name=value>]... [--output <routing>]... [--server <url>] [--force]
```

These commands use the same catalog, machine configuration, and verification cache as the editor workflow manager.
Built-in and shared-user workflows are available without a Project; when `--project` selects a Project or upward
discovery finds one, project-local workflows are added. Source precedence is `project > user > built-in` by logical
workflow ID. Bare listing returns only the effective workflow set. `--all` is diagnostic and also exposes overridden or
invalid package copies without changing precedence. Inspection reports the selected workflow's source, classification,
description, public inputs/outputs and authoring metadata, offline validation/runnability, package hash, and cached
verification state relevant to the configured server.

`comfyui status` is deliberately Project-independent and rejects global `--project`. It resolves one server for the
invocation as `--server`, then the shared user configuration, then `http://127.0.0.1:8000`, and reports connection,
ComfyUI version, and queue information without exposing arbitrary response bodies. `comfyui verify <id>` verifies one
effective workflow; omitting the ID verifies the active workflow set in the optional-Project context. Verification checks
the manifest-required node classes and every mapped node input against `/object_info`. CLI verification is diagnostic
only except for updating the disposable shared verification cache; it never repairs or rewrites packages.

`comfyui run` accepts either an explicit workflow ID or `--type <classification>`. `--type` resolves the logical
workflow ID from the shared user configuration and then applies normal `project > user > built-in` source precedence.
The two selection forms are mutually exclusive, and omitting both is invalid; NovelTea never guesses a classification or
silently falls back to the first workflow. A configured default that is unavailable remains configured and fails with a
targeted diagnostic. Classifications use the same extensible dotted namespace as workflow manifests, so future values do
not require a runner enum change. Repeated `--input name=value` arguments bind through the manifest's public contract;
values split on the first `=`, duplicate/unknown names are rejected, required/default/type semantics are checked before
network work, and one public input may drive every graph binding declared for it. Scalar inputs support string, integer,
number, and boolean values.
An `image` input accepts an explicitly named local file; relative paths resolve from the invocation working directory.
The image media handler enforces the 32 MiB source ceiling and decodes the file through NovelTea's shared/native image
inspection capability before upload.

Local image bytes are disclosed only to credential-free plain-HTTP servers addressed by a literal loopback IP (including
IPv4, IPv6 loopback, and admitted IPv4-mapped IPv6 forms). `localhost`, HTTPS, credentials, arbitrary hostnames, and
non-loopback addresses are rejected before any upload. Text-only status/verification/execution remains usable with
ordinary configured HTTP/HTTPS servers. Upload names are generated uniquely, preserve the validated media extension,
and do not expose the local basename. Online verification completes before upload; an upload failure aborts before
`/prompt` and NovelTea does not claim to roll back already accepted remote uploads.

Execution submits one uniquely identified prompt, polls HTTP history without a fixed whole-job timeout, waits for terminal
completion, and validates every declared named output before local publication. Output cardinality is exact: required
`one` produces exactly one image, required `many` one or more, optional `one` zero or one, and optional `many` zero or
more. Every downloaded image is bounded and media-validated before any local result becomes visible.

Each output has exactly one publication target. With a Project available, an output without an explicit route becomes a
normal NovelTea Asset in `assets/generated/`; every image from a `many` output becomes a separate Asset. Use repeated
`--output name=<path>` options to route selected outputs to the filesystem while leaving the others as Assets. Bare
`--output <path>` is shorthand only when the workflow declares exactly one named output. Without a Project, every
declared output must have an explicit named filesystem route before upload or prompt submission.

A cardinality-`one` filesystem route names a file. A cardinality-`many` route names a directory, and NovelTea creates
validated generated filenames beneath it. Missing parent directories are created during publication. Existing files fail
unless `--force` is supplied; `--force` applies only to explicit filesystem files and never changes collision-safe Asset
naming. File extensions must match returned image formats because NovelTea does not transcode.

Local publication is prepared as one result set only after all remote outputs are present and valid. Filesystem results
are staged with atomic rename/backup primitives, while all generated Asset records and bytes are committed in one normal
Project transaction based on a freshly reopened Project. If mixed publication fails, staged filesystem outputs are rolled
back as far as those primitives allow and no partial Asset transaction is intentionally committed. Publication failures
are reported explicitly as occurring after successful remote generation. Structured results remain keyed by logical
output ID: cardinality-`one` outputs return one metadata object or `null`, while cardinality-`many` outputs return arrays.

Ctrl-C installs an invocation-scoped cancellation handler. Once a prompt exists, NovelTea attempts to delete only that
prompt from the ComfyUI queue and returns conventional exit status 130; it does not call the global `/interrupt` endpoint
or clear unrelated jobs. Independent `comfyui run` invocations remain concurrent and use distinct client/prompt IDs.
With `--json`, execution still produces exactly one final compact envelope on stdout and no stderr output.

Built-in ComfyUI packages are embedded directly into the self-contained standalone executable. A relocated `noveltea`
therefore retains the built-in workflow catalog and execution contracts without Electron resources, sibling workflow
files, project-local JavaScript, Node, or Sharp. User and Project packages remain external mutable sources layered over
those embedded built-ins by normal `project > user > built-in` precedence.

Shared user packages live under `<NovelTea user config>/comfyui/workflows/`. The versioned
`noveltea.user-config` document at `<NovelTea user config>/config.json` owns durable user preferences,
shared ComfyUI settings, and shared export configuration. Its ComfyUI section contains the server URL,
per-request timeout, and logical default-workflow mappings keyed by arbitrary valid dotted classifications;
editor enablement and periodic connection-check cadence live in the preferences section rather than the
ComfyUI machine-settings section. `NOVELTEA_USER_CONFIG_ROOT` therefore provides hermetic user configuration,
workflow, and cache storage for CI. An invocation `--server` override is ephemeral and does not rewrite the
shared configuration.

The editor's Generate Image and Edit Image surfaces are thin Project-session adapters over this same execution core.
They use the same catalog/default resolution, verification, public bindings, HTTP history polling, prompt-specific
cancellation, image validation, and publication preparation. Edit Image first reads the selected source Asset through
editor-owned Project authority, then hands a private temporary local image to the shared secure media handler. Therefore
`localhost` is not an editor exception: use a literal loopback server such as `http://127.0.0.1:<port>` when local image
bytes must be uploaded. The workflow manager retains image-specific automatic inference, while its strict current manual
manifest editor can author or repair arbitrary named generic contracts and future classifications.

## Native daemon lifecycle

The installed CLI defaults to a native C++ per-user broker for Project work.
The broker uses one resident native owner per canonical Project root and
one-job native disposable workers for heavy shader, Test, export and ComfyUI
operations. The broker's protocol/build identity isolates incompatible
instances; owners hold source-generation authority, while heavy jobs receive
pinned snapshots and reject stale publication. CLI reads and transactional
edits share this authority with the editor through physical disk revisions,
not an in-process editor Project. Broker failure can fall back to local C++
execution for replay-safe commands; uncertain mutations are never replayed.

`noveltea daemon status` reports running state, protocol, build identity and
process information. `noveltea daemon stop` drains the broker; no public
`daemon start` command is required. `--no-daemon` or `NOVELTEA_NO_DAEMON=1`
selects the native local execution path. Both execution paths accept the same
stdin contracts: `test run-spec`, `test run-ui-spec` and
`localization reconcile --apply` (one UTF-8 JSON value). See
[production qualification](../architecture/certifications/NATIVE_AUTHORING_PRODUCTION_QUALIFICATION.md)
for restart, cancellation, source-race and editor/CLI independence evidence.

The retired QuickJS worker architecture, earlier performance notes and
candidate-only routing are in the [migration archive](../archive/reports/NATIVE_CLI_CUTOVER_HISTORY.md).

## Validation and Test verdicts

`validate` checks Project authoring structure, references, and supported static semantic rules;
it does not execute Lua or guarantee successful runtime execution. Room pre-commit command eligibility
is a static rule and is checked during validation. Compiled Project admission remains a separate
runtime boundary, and dynamic hook/capability failures are diagnosed when exercised.

### Validate unsaved working sources (#628)

`noveltea validate --working --json --project <directory>` explicitly validates the
editor-published, unsaved working-source projection **without opening the editor,
saving the Project, or changing any tracked file**. Omit `--working` to validate
saved Project files exactly as before. The standalone CLI works even when the
editor is closed; an active editor must first flush its working-source projection
to make the latest acknowledged edits available.

The CLI verifies the working manifest's Project identity, the native recovery
checkpoint, each represented physical owner's saved-source revision and immutable
baseline, then validates a disposable read-only composition through the normal
native validation pipeline. Diagnostics in represented YAML files identify their
repairable `.noveltea/editor/working/files/<physical path>` location. Valid
saved Project content that has no corresponding working-file override is retained
in the validation view, so cross-owner references are still checked. No editor
IPC, daemon session, or separate validation schema is required.

Pending editor input that cannot be represented as authored source, missing or
corrupt evidence, stale physical source revisions, unsafe paths, and simultaneous
file/deletion markers result in a non-success diagnostic rather than a misleading
clean result. This command does not import or reconcile an agent's edits into
the native checkpoint, and does not certify compiled runtime behavior.

For single authored Tests and stdin `run-spec`/`run-ui-spec`, `native.report.passed` is the Test
verdict. A false verdict produces `success:false`, exit code `6`, and `native.test.failed`, while
retaining the full native report. Native `ok:true` means playback produced a report, not that the
Test passed. Cold, cached, daemon, JSON, and human paths share this status precedence; human output
must not print success for a failed Test. Warning diagnostics alone do not fail playback, and a
diagnostic expectation cannot turn a real runtime error into success. See the
[authored-Test contract](../public/concepts/authored-tests.md) for supported warning-path witnesses.

## Native validation and runtime caches

The native C++ Project owner retains exact physical source generations and
scoped validation state in memory; unchanged source can reuse its current
validation evidence across ordinary CLI requests. The disposable on-disk
native clean-validation cache is a restart accelerator only: missing, invalid,
incompatible or corrupt entries trigger fresh native reconciliation, never a
legacy ScriptC fallback. Source and Asset changes must be re-proven before a
cached result or heavy-output publication can be accepted.

Public `validate` first admits the Project's schema, semantics and localization.
If that admission succeeds, portable sources, distribution notices, physical
Drop Surface masks, font coverage, Material/shader checks and eligible Compiled
Project/ActiveText checks contribute independent findings. A missing entrypoint
skips only Compiled Project lowering and reports `COMPILER_ENTRYPOINT_REQUIRED`.
The same pipeline serves daemon and `--no-daemon` validation. Mixed failures
use exit-code precedence 70 > 5 > 3 > 6 > 4 > 0; a downstream portable-source
`WORKSPACE_SOURCE_READ` is exit 4, whereas a Stage 1 workspace parse failure is
exit 3. Font coverage errors and native shader/tool errors are exit 6.

Runtime and authored-Test caches are separate from editor dirty state. Native
Test catalog entries have their own freshness checks; source changes invalidate
the affected runtime or catalog evidence. Runtime Packages, editable Project
bundles and game-player exports exclude disposable authoring cache state.
See [native cache and source authority](project/NATIVE_AUTHORING_WORKER.md)
and [production certification](../architecture/certifications/NATIVE_AUTHORING_PRODUCTION_QUALIFICATION.md)
for the current detailed contracts. Retired ScriptC cache implementation
notes are preserved in the [migration archive](../archive/reports/NATIVE_CLI_CUTOVER_HISTORY.md).

## Machine-readable protocol

Use `--json` on NovelTea command surfaces that support the structured protocol. Expected success and failure produce exactly one compact JSON object followed by one LF on stdout and keep stderr empty. The envelope includes `success`, `exitCode`, and deterministic `diagnostics`; source-aware diagnostics carry stable paths/codes and source locations when available. Restricted YAML read failures preserve the parser’s reason (for example, ambiguous mapping keys), rather than replacing it with a generic malformed-record message.

Exit categories are:

```text
0   success
2   CLI usage
3   workspace/discovery
4   semantic/preflight
5   mutation/concurrency
6   native shader/tool failure
70  unexpected internal failure
130 interrupted by SIGINT during an active CLI operation
```

Raw `noveltea shaderc ...` intentionally preserves bgfx shaderc's argument/output/return-code behavior rather than wrapping it in NovelTea's JSON taxonomy.

Raw `noveltea texturec ...` preserves bimg texturec's argument/output/return-code behavior and supports the upstream bimg texture formats and conversion options.

Once either raw command name is encountered, **all following arguments** are passed to the embedded tool unchanged, even arguments named like NovelTea global options (`--help`, `--version`, `--json`, or `--project`). Global NovelTea options must precede the raw command name; in particular, `--json` still cannot wrap a raw tool's output.

## Concurrency and transactions

Non-dry-run structural operations write through the same workspace transaction service as editor structural mutations. NovelTea writers use the project writer lock and exact target revisions; stale or concurrent changes fail closed rather than overwrite. A pending transaction needing recovery also causes a dry run to fail rather than mutate recovery state.

The CLI does not require Electron or an open editor. If an editor is open, its workspace watcher observes the committed source-tree result and reconciles it using the normal external-change rules documented in `project/PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md`.

## Build and release

Build the local executable with `pnpm -C editor run noveltea:build`. To exercise native compilation
with a saved project, run `noveltea --no-daemon --project path/to/project package export --output /tmp/game.ntpkg`
and inspect the archive with `unzip -t /tmp/game.ntpkg`.

The native C++ build identity, executable hash, engine worker hash and resource
closure are checked against the actual installed binary, independent of the
build-time JavaScript schema generator. Tagged releases publish `noveltea-<tag>-linux-x64.tar.gz` and
`noveltea-<tag>-windows-x64.zip`, include both in `SHA256SUMS`, and attest their build provenance.
Each archive contains the certified `noveltea` host plus the native UI-test runner and system assets
needed by `run-ui-test`; host editors embed the same certified native-tool closure. Release packages
contain no TypeScript source, first-party source maps, Node installation, sibling shaderc binary, or
retired editor helper. See `BUILD_AND_DISTRIBUTION.md` and the
[production qualification ledger](../architecture/certifications/NATIVE_AUTHORING_PRODUCTION_QUALIFICATION.md).
