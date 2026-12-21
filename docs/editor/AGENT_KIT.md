# Agent Kit

The native CLI cutover does not delete generated schema references, curator
provenance or the Agent Kit payload. Schema **generation** remains build/tooling
work; it must not restore the old TypeScript Project validator to the shipped
CLI. See [#541 handoff](NATIVE_CLI_CUTOVER_HANDOFF.md).

NovelTea embeds a derived Agent Kit in the standalone `noveltea` CLI. It provides generated compact project-format references, contract references, LuaLS stubs, runnable recipe excerpts, raw schemas, built-in system UI sources, and coding-agent guidance without making generated documentation part of tracked project source.

## Generated manifest

Under [Compatibility Version Policy](../architecture/SCHEMA_VERSION_POLICY.md), `.noveltea/agent/manifest.json` is an unversioned derived artifact carrying schema identity `noveltea.agent-kit.manifest`, the packaged `cliVersion`, `projectWorkspaceVersion`, a deterministic SHA-256 for every generated kit file except the manifest itself, and the normalized curator-provenance snapshot described below.

`noveltea agent sync` atomically replaces any older or stale generated layout under `.noveltea/agent/` rather than preserving compatibility files or independent manifest versions. Sync never performs project-schema migration. If the installed CLI cannot understand the project's workspace version, sync fails with a diagnostic directing the user to update/open the project through the editor.

## Source and generated content

`editor/agent-kit/` is the sole checked-in hand-authored prose root for the Agent Kit. It contains:

- `GUIDE.md` — concise task and diagnostic router across the synced kit;
- `guides/` — terse, invariant-first coding-agent guides covering project model/state tiers, spatial/3D/humanoid, Stage Controllers, interactions, story/VN/Profiles/Rollback, audio/video (including shipped Cinematic Playback), presentation/localization, and authored Tests;
- `workflows/` — concise coding-agent operating procedure (`AUTHORING.md`);
- `technical/` — focused authoring/runtime surfaces outside Project schemas (ActiveText, Lua 5.5, Stage Controllers, RmlUi/RCSS/Layouts, and shader invariants).

Generated payload surfaces emitted alongside those sources are:

- `reference/` — compact Markdown derived from workspace Zod schemas, `engine/contracts/*.json` (Materials, Stage Node attachments, RmlUi `noveltea` data model, runtime Lua API, Stage Controller API), and `tools/editor_tool/native_cli_help.txt`;
- `types/noveltea.lua` — generated LuaLS `---@meta` stubs covering runtime and Stage Controller APIs;
- `examples/` — verified excerpts rendered directly from `tests/doc-examples/`;
- `schemas/` — raw workspace-v1 JSON Schemas (exhaustive fallback);
- `system-layouts/` — exact `engine/assets/system/ui/` files plus generated `manifest.json`.

Machine-readable schemas are derived from the exact workspace-v1 Zod/contextual codecs rather than maintained as a second handwritten format definition. `schemaSources` in `editor/src/shared/project-schema/schema-reference.ts` owns the shared source list for raw schemas, compact Markdown under `.noveltea/agent/reference/`, and the website reference. `schema-reference-model.ts` normalizes input JSON Schema once into field requirements, defaults, constraints, explicit variants, named/shared/recursive definitions, and NovelTea semantic metadata; both presentation paths consume this model. Astro never interprets JSON Schema independently. The workspace manifest codec is shared directly with the executable workspace loader, including Inventories and Interactable Instances. Project-wide workspace/path rules that are not properties of one schema live in the single agent workflow and executable workspace validation rather than in a second structural manual.

The shared reference also projects Material roles and presets from `engine/contracts/materials.json`, Stage Node attachment rules from `engine/contracts/stage-node-attachments.json`, and command help from `tools/editor_tool/native_cli_help.txt`. The Agent Kit emits these as `reference/materials.md`, `reference/stage-attachments.md`, and `reference/cli.md`. The website uses the same contract data and codec-checked sparse YAML examples.

The Lua reference and LuaLS stubs share named argument tables and optional fields from `engine/contracts/lua-api.json`. Keep Lua keys distinct from workspace YAML keys. A profile grants invocation authority. Some functions remain visible when a profile denies calls. The module environment supplies `import` separately, and only Bootstrap can register hooks.

The exact engine-owned `engine/assets/system/ui/` tree is emitted under `.noveltea/agent/system-layouts/ui/`. A generated `.noveltea/agent/system-layouts/manifest.json` is the authoritative compact index for system-role fallbacks, contextual built-in Layouts, shared supporting files, and the universal RCSS baseline cascade. Payload generation rejects missing or unindexed UI files. Agent guidance points to that generated manifest/source instead of maintaining a second handwritten role/path table.

Curator-only provenance and drift tracking live in `editor/agent-kit-provenance.json`, deliberately outside `editor/agent-kit/` so recursive source collection cannot turn maintenance metadata into agent-facing content. Each hand-authored document under `editor/agent-kit/` must have exactly one provenance entry with a review date, curation strategy, source references, and granular `watches` entries specifying eligible non-C++ contract inputs (including JSON section/ID pointers such as `engine/contracts/lua-api.json#namespaces.audio`) paired with deterministic SHA-256 content fingerprints. `.cpp` implementation files are never allowed in `watches` or `sources.areas`. Payload generation rejects missing document provenance, disallowed C/C++ watch paths, or unknown source identities, and copies the normalized snapshot into `manifest.json`. RmlUi section watches follow nested projection references, including array items. A guide covering one projection can watch `#types.DialogueProjection` without tracking unrelated roots. Run `node scripts/contracts/check-docs-drift.mjs --target agent-kit` offline (safe on shallow CI clones) to detect drift without git history.

### Runnable examples

Each directory in `tests/doc-examples/` is a self-contained Project. Edit the Project first.
`loadDocExamples` in `editor/src/shared/agent-kit/doc-examples.ts` selects source files for
the website and the generated `examples/*.md` recipes. The Dialogue manifest marks just the
System Layout setting for extraction. The regular kit manifest hashes the rendered recipes.

Run `native_cli_doc_examples` for warning-clean validation, authored Tests and the Model render.
Local builds without a compiler identity need `pnpm -C editor run noveltea:build` for playback.
Build `noveltea_host_tests` and run it with `'[doc-examples]'` for real controller dispatch,
Activity settlement and speaker RMS. The host build compiles the Projects with the native
compiler certification tool. Rebuild after editing any example source.

In Play, follow the cube prompt or press C in the Model studio. The latter uses the procedural
animated Model from `tests/projects/animated-model-reference/` and the bone-gaze avatar from
`tests/native_cli/procedural_vrm_fixtures.py` with unused first-person metadata omitted.
The audio Project uses the same reference Project’s facial Model and alternates half a second
of its synthetic voice tone with half a second of silence.

### Schema semantics and checked examples

Source omissions are defined by the workspace defaults registry in
`editor/src/shared/project-workspace/sparse-record-yaml-source.ts` and generated into native
contracts by `editor/scripts/generate-native-schema.mjs`. Source reference generation uses these
rules for nested labels, partial timelines and cue positions, and variant-specific defaults.
`noveltea fmt --strip-defaults` uses normalized-equivalence and comment-preservation checks;
`noveltea agent sync` publishes the corresponding source reference, not normalized wrappers.

Use `withSchemaDocumentation` from `schema-documentation.ts` beside canonical Zod definitions for
non-obvious public semantics: descriptions, semantic/cross-field constraints, lifecycle, status,
related concepts, and examples. Obvious fields need no annotation. Metadata uses Zod's supported
registry/metadata conversion boundary, not a second schema system. Generated Markdown is never
checked in as a source corpus.

Semantic annotation examples contain exact normalized JSON fragments and a title; larger examples may import a checked JSON fixture
and carry its source path. Generation rejects non-JSON values and examples that fail the annotated
canonical schema. Source attribution is not an unchecked example link: the imported value is still
embedded and validated. These are semantic fragments, not copy-ready YAML templates or proof of project-wide reference or
runtime validity; the generated references include codec-checked YAML source examples. `noveltea validate` remains the contextual authority. The Interactable metadata
covers quantity versus aggregate creation, stackability restrictions, Location semantics, and a
complete Instance example.

`schema-reference-json.ts` isolates conversion and example checking for all outputs. It uses
`z.toJSONSchema` with input semantics. `schema-reference-source.ts` projects the same converted schema
through the tracked YAML codec's omissions, typed reference spellings, and Condition shorthand for
the compact reference, website, and raw fallback alike. Zod and the executable codecs remain
authoritative; no second admission schema is created. One narrow Zod tuple-definition lookup repairs the converter's
omitted tuple cardinality; it is not a general Zod-internals walker. JSON Schema still cannot express
all refinements or contextual checks, so generated guidance explicitly retains executable validation.
Explicitly named structures reused by multiple schema documents are emitted once in
`reference/common.md`; domain documents reference those names instead of repeating their full shape.
Compact Markdown inlines anonymous converter reuse, so JSON-Schema implementation names never become
public authoring vocabulary. Raw fallback schemas retain standard local `$ref` reuse to avoid
duplicating large recursive/shared structures.

Release builds embed the checked-in `editor/agent-kit/` source, curator provenance, and exact built-in system UI source as a compressed C++ Agent Kit payload generated at build time by `editor/scripts/generate-native-agent-kit.mjs`. `noveltea agent sync` composes those exact source texts with compact references, LuaLS stubs, runnable recipe excerpts, and JSON Schemas generated from the shared Zod schemas and `engine/contracts/*.json`, plus the generated system-Layout/baseline manifest, then writes and validates deterministic hashes/provenance. Hand-authored Markdown and built-in RML/RCSS are copied byte-for-byte; generated reference Markdown is produced from the schema/contract pipeline and is never checked in as an editable Agent Kit source. This work is command-local: ordinary CLI operations do not generate the Agent Kit schemas or system-Layout reference tree. See `CLI.md` for the native CLI contract.

## Project bootstrap and sync

New projects contain a root `AGENTS.md` with a clearly marked NovelTea-managed bootstrap block that tells agents to resolve the executable from `NOVELTEA_CLI` when set, otherwise PATH, before running `noveltea agent sync`. That rule applies to every command example and invocation. Users own all content outside that block. Project creation also creates a root `.gitignore` containing `/.noveltea/` and `/dist/` when the file is absent; it never rewrites an existing `.gitignore`.

`noveltea agent sync` atomically and idempotently refreshes `.noveltea/agent/` as one complete generated directory. Candidate validation compares the complete file inventory as well as content, so obsolete files from a previous layout force regeneration and disappear when the candidate replaces the old kit. It also inspects the managed root bootstrap and reports missing, outdated, or malformed blocks without failing ordinary sync. `noveltea agent sync --fix` explicitly creates a missing `AGENTS.md`, inserts a missing block after an initial H1 (or at the start otherwise), or replaces only a valid outdated block. Malformed or duplicate markers require manual repair and make `--fix` fail without guessing. Content outside a valid block is preserved byte-for-byte.

Sync creates the canonical root `.gitignore` when it is absent. When an existing regular file contains both `.noveltea` and `dist` anywhere, NovelTea assumes the required rules are handled; when either is missing, sync succeeds with `AGENT_LOCAL_STATE_NOT_IGNORED` and leaves the file untouched. `--fix` does not modify an existing `.gitignore`. A non-file `AGENTS.md` or `.gitignore` is an error.

`noveltea repair project` uses the **same** embedded payload and sync writer as
`agent sync --fix`, but first recognizes a Project Candidate without normal
manifest admission. It supports damaged/missing manifests with independently
recognizable NovelTea evidence, and requires `--confirm-weak` plus an explicit
directory for a lone unrecognized manifest. It preserves every authored Project
source byte; the only allowed outputs are `.noveltea/agent/`, a managed
`AGENTS.md` block, and a missing `.gitignore`. Target-path checks are scoped to
these NovelTea-owned outputs, not unrelated source symlinks. See [CLI](CLI.md)
for the selection, consent, diagnostics and newer-workspace warning contract.

The generated kit tells agents to edit tracked YAML/Lua/RML/RCSS source directly, complete coherent multi-record authoring edits before treating validation as final, optionally run `noveltea fmt` (`--strip-defaults` only on explicit request), inspect expanded records with `noveltea entity inspect`, run read-only `noveltea validate`, and reserve semantic CLI commands for operations requiring canonical initialization, whole-project knowledge, transactions, external tooling, or execution. `GUIDE.md` routes agents through `guides/` first, generated `reference/` and `types/noveltea.lua` second, `examples/` and initialized/existing records third, and raw `schemas/` only as an exhaustive fallback. `workflows/AUTHORING.md` contains the agent-only operating procedure. `technical/` contains authoring-language/runtime surfaces outside Project schemas. `.noveltea/` is never a compilation input or authoring source.

## Editor coexistence

The project watcher ignores `.noveltea/`, so running `noveltea agent sync` while the editor is open must not publish an AuthoringProject mutation. Tracked external edits continue through the normal three-way reconciliation path described in `project/PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md`.

## Certification

Native CLI certification covers composition of byte-exact agent-only sources, generated compact references/LuaLS stubs/recipe excerpts/raw schemas, section-fingerprinted provenance inclusion, byte-exact built-in system Layout/baseline references, system-role mapping, baseline cascade metadata, bootstrap inspection/repair, relative-link and hash verification, stale-layout replacement, repeated idempotent sync, rollback on injected swap failure, and independent candidate recognition/consent without workspace admission. Installed distribution verification also exercises standalone relocation, candidate preparation, and the absence of prohibited first-party source maps or external runtime dependencies.
