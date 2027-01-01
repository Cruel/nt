# Compatibility Version Policy

## Governing Rule

NovelTea versions **compatibility boundaries**, not schemas merely because they are serialized,
persisted, validated, or represented as JSON.

A contract earns an independent compatibility version only when one build, installation, process,
or durable artifact may be produced independently and consumed later by another compatible build,
installation, or process. Nested implementation state inherits the compatibility boundary that owns
it. Disposable state, caches, generated reports, and same-build internal documents remain strictly
validated but are not independently versioned.

NovelTea is unreleased. Every compatibility boundary is currently in the `development` lifecycle and
is fixed at version **1**. Incompatible development changes replace the current V1 shape atomically;
they do **not** increment a version. A version may begin advancing only after that boundary is
explicitly promoted to `stable`.

Agents and contributors must never infer a compatibility-version bump from a schema edit. A bump is
an explicit compatibility/release decision.

## Current Compatibility Boundaries

`cmake/schema_version_policy/contracts.tsv` is the authoritative inventory. It names the producers and consumers
of each boundary, which all change together. The current boundaries are:

| Boundary | Version | Meaning |
| --- | ---: | --- |
| Project Workspace Format | 1 | Authored project files on disk. |
| Portable Project Bundle | 1 | Shareable `.ntproject` archive containing one clean editable Project Workspace. |
| Compiled Project Format | 1 | Compiler output consumed by a compatible runtime. |
| Save File Format | 1 | Physical `.ntsav` representation. |
| Player Template Format | 1 | Installable/downloadable player-template package and descriptor. |
| Player Runtime API | 1 | Editor-generated bootstrap/package metadata consumed by the player. |
| Prepared Media Manifest | 1 | Private normalized video representations consumed below Animation semantics. |
| Prepared Model | 1 | Geometry, hierarchy, materials, separate texture metadata and validated clip sections. |
| NovelTea User Config Format | 1 | Shared `~/.noveltea/config.json` for editor and CLI. |
| ComfyUI Workflow Manifest | 1 | Importable/shareable ComfyUI workflow package manifest. |
| Editor Runtime Protocol | 1 | Editor/runtime preview, playback, profiling, and related IPC. |
| Runtime User Settings Format | 1 | Player-side user settings that survive game/runtime updates. |
| Player Profile Registry Format | 1 | Per-Project profile IDs, display labels and active profile. |
| Player Profile State Format | 1 | Cross-playthrough seen identities, Unlocks and Profile Properties. |
| CLI JSON Protocol | 1 | Machine-readable `noveltea --json` interface. |
| Daemon Protocol | 1 | Private standalone CLI client/broker/worker framing and compatibility identity. |
| Working Validation Protocol | 1 | Editor to its native validation worker. |
| Engine Render Request | 1 | CLI to engine worker: what to render. |
| Engine Render Response | 1 | Engine worker to CLI: the result. |
| Capture Manifest | 1 | `capture.json`: times, inputs and settings of a Continuous Capture. |
| Capture Pose Data | 1 | `poses.jsonl`: per-frame local and model-space node 4×4 matrices and optional TRS transforms in metres, glTF axes and `xyzw` quaternions. |
| Capture Speech Telemetry | 1 | `speech.jsonl`: per-frame sampled 15-viseme weights, closure, speaking presence, mouth override, blink weight and RMS for Continuous Capture with speech. |
| Avatar Review | 1 | `review.json`: stills, expression sheet, avatar summary, warnings and skipped items from `noveltea review`. |
| Authored Test Record | 1 | Project Test records. |
| Editor Playback Spec | 1 | Test steps and expectations sent to the engine. |
| Editor Playback Report | 1 | Results of a played Test. |
| Prepared Media Cache | 1 | Reused converted video. |
| Video Preparation State | 1 | The editor's video import queue. |
| Native Clean Validation | 1 | Saved validation results of an unchanged Project. |
| Native Asset Import Journal | 1 | Recovery of an interrupted Asset import. |
| Local Build Package | 1 | Shared third-party packages in the local build cache. |
| Benchmark Run Configuration | 1 | Portable standalone benchmark run/preset configuration consumed by the benchmark runner. |
| Benchmark Result | 1 | Portable local benchmark report used for later reproducibility and comparisons. |

The Prepared Media Manifest has its own version because its representation metadata may change
independently of authored Animation and player bootstrap semantics. A manifest without a version is
rejected; packages and caches must be regenerated.

Externally owned compatibility contracts are inventoried separately in
`cmake/schema_version_policy/external-contracts.tsv`. They retain the upstream
version and exact pinned contract rather than receiving a parallel engine schema.
The narrative Story catalog is the one approved exception: experimental
`schema: '0.1'`, owned by `Cruel/noveltea-skills`, consumed through generated native
inputs. Its in-place/current-only policy remains upstream-owned; see
[distribution and verification](../editor/NARRATIVE_CLI.md#updating-the-story-contract).
The NovelTea-owned development/version-1 rule above does not rename or bump this
external contract.

No other current schema has an independent compatibility epoch unless it is first added to the
appropriate inventory by an explicit architecture decision.

## What Is Not Independently Versioned

Examples include the assembled `AuthoringProject`, editor project/local/session state, individual tab
and draft payloads, preview documents nested inside Editor Runtime Protocol, shader/material preview
documents, prepared runtime artifacts, workspace transaction journals, caches not listed above, export
profiles and generated export manifests, template registry records, certification/build reports,
resource-alias manifests, generated Agent Kit manifests, the runtime-package manifest itself, and the
RAM-only portable resident Project snapshot plus owner-rehydration metadata nested inside the Daemon
Protocol/build lifetime.

These contracts should still use strict schemas, discriminators, validation, hashes, or regeneration
rules where useful. Removing a numeric version does not make them loosely typed.

For disposable or regenerable data, incompatibility means discard/regenerate. For authored project
records, compatibility inherits Project Workspace Format. For compiled runtime records, compatibility
inherits Compiled Project Format. For preview/runtime messages, compatibility inherits Editor Runtime
Protocol. Runtime-package/bootstrap metadata crossing the editor-to-player seam inherits Player
Runtime API. RAM-only resident daemon documents inherit the exact daemon build plus Daemon Protocol
identity and accept only their current shape; they do not add a snapshot-format epoch or migration
reader.

## Development and Stable Lifecycles

### `development`

- The compatibility version must remain `1`.
- The canonical shape may change incompatibly at any time.
- Producers, consumers, fixtures, tests, and documentation move together.
- Normal readers support only the current shape; do not add migrations, aliases, dual readers, or
  missing-version fallbacks for replaced development shapes.

### `stable`

Promotion to `stable` is an explicit release/architecture decision recorded in the inventory. After
promotion, an incompatible boundary change requires an explicit version bump and an explicit decision
about compatibility/import behavior. Source API names still remain stable; version suffixes are used
only for deliberately coexisting historical decoders/types.

## Stable Source Naming

Current source APIs and filenames do not carry their serialized compatibility number. Prefer:

```text
CompiledProjectWire
compiledProjectWireSchema
parseCompiledProjectWire()
serializeCompiledProjectWire()
compiled-project.ts
COMPILED_PROJECT_WIRE.md
```

Do not use current-only names such as `CompiledProjectWireV1`, `foo-v2.ts`, or schema identities such
as `noveltea.foo.v2`. A `V1`/`V2` source suffix is justified only when multiple historical versions
intentionally coexist in the same source tree.

Likewise, current user/config/cache paths should be stable (`config.json`, `templates/`,
`verification-cache.json`) instead of embedding the current compatibility number.

## Boundary-Specific Notes

### Project authoring

Project Workspace Format owns authored-project persistence. The assembled `AuthoringProject` is an
in-memory validated aggregate and has no independent version.

### Save files

Save File Format owns the physical `.ntsav` envelope. The inner runtime save-state document is not
independently versioned. `saveContract` is deliberately separate: the file-format version answers
whether the runtime can decode the save file, while `saveContract` answers whether a particular
compiled game can safely consume its contents. The current development payload requires
`revealPage` in every Dialogue position to distinguish the two sides of a page boundary.
Older development payloads without that field are rejected, not migrated; the V1 envelope
remains at the development version required by this policy.

### Player templates

A template records three independent compatibility facts:

- Player Template Format version;
- Compiled Project Format version;
- Player Runtime API version.

Do not split Player Runtime API into per-document `runtimePackageApi`, `playerConfigApi`, or similar
epochs when those documents cross the same editor-to-player seam.

The `.ntpkg` manifest therefore carries `runtime_api_version`, not its own package-format epoch. That
field is the Player Runtime API version and must use the same constant as player bootstrap/config
validation.

### User configuration

Durable editor and CLI settings share `~/.noveltea/config.json`. Consumers may use only the sections
they need. Subsections such as ComfyUI or export/signing configuration do not have independent format
versions; they inherit NovelTea User Config Format.

### Editor/runtime communication

Preview documents, playback messages, profiler payloads, and related packets inherit one Editor
Runtime Protocol version. Individual packet/document schemas may have discriminators but not separate
numeric compatibility epochs.

## Failure Semantics

- Wrong/malformed durable boundary input: reject it rather than guessing or migrating it implicitly.
- Invalid disposable/local/cache state: discard or regenerate it.
- Invalid nested authored state: fail according to the owning Project Workspace validation policy.
- Wrong editor/runtime protocol: reject the message/candidate and preserve the last valid runtime or
  preview state when applicable.
- Wrong template compatibility declarations: keep the descriptor parseable when practical so the
  editor can report a precise compatibility mismatch, but do not use the incompatible template.

Historical conversion is permitted only through a separately named/imported conversion path when it
becomes a product requirement.

## Automated Guardrails

The schema-version policy checker validates the authoritative compatibility inventory and rejects
development rows whose version is not `1`. It also scans production source for common accidental
version-proliferation patterns such as version-suffixed NovelTea schema identities, current model/type
names ending in `Vn`, and version-numbered user/config/cache paths.

`rules.tsv` and `exceptions.tsv` enforce focused compatibility-debt patterns. Exceptions must be
narrow, reviewed, and exact-counted so stale exemptions fail the checker rather than silently
accumulating.

Run the policy with either:

```sh
cmake --build <build-dir> --target noveltea-schema-version-policy
pnpm -C editor run check:schema-version-policy
```

Behavioral tests remain mandatory. Static policy checks supplement rather than replace producer/
consumer and rejection coverage.

<!-- not-in-repo: foo-v2.ts -->
