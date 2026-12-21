# Project Workspace Format

NovelTea projects use workspace v1. A project's identity is its root directory; its manifest is
always `<project-root>/project.yaml`. Normal editor, compiler, preview, export, and workspace open
paths accept no legacy monolithic project file or alternate manifest name.

## Parallel native admission certification

The host-only native authoring prototype (`tools/project_authoring/room_session.hpp`,
`ProjectSession`) can now admit an existing workspace-v1 root and project manifest, validate and
normalize the manifest using the generated native `WorkspaceManifest` contract, inventory its
tracked YAML owners, distinguish freeform `scripts/`, `shaders/`, and `assets/` source paths from
referenced Project notice/Asset attachment source paths, unrelated untracked files, and
ignored `.noveltea/` and workflow state, and apply generic revisioned Project Settings/export
edits to `project.yaml` without rewriting other files. It rejects retired JSON owners, missing
required tracked fragments, invalid canonical record paths, malformed YAML, and invalid schema
versions. Source-directory symlinks within the Project root are enumerated using their visible
Project-relative paths; escapes and recursive directory cycles fail closed. The native fixture
certification and TypeScript/Zod differential test exercise the
admission and save/reopen boundary.

This is a **certification-only parallel host path**, not an editor/CLI/project-open cutover.
Traits, tracked editor metadata, complete contextual source validation, cross-record reference
resolution, and crash-safe multi-owner transactional saves remain under subsequent #474 tickets.
The production TypeScript workspace remains authoritative until the specified atomic cutover.

## Tracked source

`project.yaml` has schema `noveltea.project.workspace` at version `1` and owns project identity,
project settings, top-level export configuration, the stable Bootstrap Module reference, entrypoint,
the nullable Project-level undefined-Interaction fallback program, Project-level Inventory
declarations, and the infrastructure-level `interactableInstances` registry.
The Instance registry is not an Explorer collection and is not persisted under `records/`.
`/settings` is the
Project Settings subtree; `/export` is the independent Export save-unit subtree containing the
built-in Runtime Package policy and portable platform profiles. Profile selection and other execution
choices remain editor-local. `traits.yaml`, the tracked `i18n/` tree, and `editor.yaml` are required
contextual source. The canonical Message model is physically split for source-owner and locale merge
locality: `i18n/project.yaml` owns Source/Default/locale policy plus the managed Source-locale lock;
`i18n/messages.yaml` owns explicit local/named Messages, structured ownership overrides, and Message-level Context/Translator-note
guidance; `i18n/usage-notes.yaml` owns authored per-occurrence Usage notes; `i18n/tracking.yaml` owns
managed free-form source tracking; `i18n/orphans.yaml` owns disappeared Messages with retained work;
`i18n/locales/<locale>.yaml` owns sparse target translations; and `i18n/assets/<locale>.yaml` owns
sparse localized-Asset targets. Empty locale/Asset chunks are absent rather than placeholder files.
The composed model has one Source locale, one Supported Default locale, explicit
Supported/work-in-progress locale metadata with optional parent locale inheritance, and a nullable
`sourceLocaleLock`. Once substantive target translation or localized-Asset work exists, parsing
materializes that lock to the current Source locale; subsequent file-first edits that change
`sourceLocale` while retaining the lock are invalid. Stable UUID
identities for explicit local/named Messages, sparse target translation records keyed by stable
Message identity, sparse `structuredMessageIds` ownership overrides used only when an editor-mediated
semantic refactor must preserve an existing structured Message identity across a path change, and
`sourceMessageTracking` entries for free-form managed Lua/RML occurrences. Those entries are keyed by
source family plus semantic owner/source path and keep the last managed source/guidance occurrence
snapshot together with compact source-snapshot, structural, anchor, and source fingerprints and the
durable Message ID; they never inject opaque tracking IDs into Lua, RML, or structured gameplay source.
`orphanedMessages` retains disappeared free-form Message snapshots plus valuable target translation,
review, provenance, and guidance work outside the live catalog until an author relinks or discards it.
Each target translation record stores target text, the compact
semantic source fingerprint it was translated from, current-content origin (`human`, `ai`, `imported`,
or `unknown`), human review state (`needs-review` or `reviewed`), optional compact provider/model
provenance, and optional presentation/guidance acknowledgement fingerprints. Missing is represented by
absence. Current/Outdated freshness and presentation/guidance attention are derived by comparing those
fingerprints with current source/guidance; they are not additional persisted workflow enums.
Schema-designated player-facing structured text remains colocated with its owning Room, Dialogue,
Scene, Verb, Map,
archetype, or other gameplay record. Structured local Messages normally derive an opaque stable
Message identity from semantic record/nested IDs plus the field role/path; an ownership override wins
when a known refactor has moved that same Message. Source prose is therefore not copied into the detached `i18n/` Message records,
does not participate in identity, and survives prose edits, stable-ID reordering,
and editor-mediated owner renames without losing target translations or Message identity. Ordinary IDs, record labels,
developer notes, filenames, and generic gameplay strings are not localized merely because they are
strings. Direct structured-file edits are discovered read-only from the same deterministic ownership
rules. Managed Lua/RML edits are likewise analyzed read-only; `noveltea localization sync` is the
explicit mutation boundary that materializes definitely new identities and deterministic one-to-one
tracking updates. Ambiguous duplicate/many-to-many cases remain unresolved for `noveltea localization
reconcile` rather than being guessed. Reconciliation can relink a current occurrence to exactly one
prior/orphaned Message identity, create independent new identities, move valuable abandoned work to
Orphaned storage, and garbage-collect valueless stale tracking. Validation, preview, source analysis,
and passive editor watching do not
materialize tracking metadata or dirty the workspace. The editor's
Localization workspace joins these derived Messages with explicit Messages for translation and usage
views. Identical local source text is only an informational reuse hint. Promotion to a named Message
keeps the canonical stable Message ID and target/review/provenance work, then rewrites only explicitly
selected supported structured, managed Lua, and RML usages to the named key in one Project mutation.
Conflicting target work blocks linking instead of being discarded. Making one usage of a shared named
Message local rewrites that supported structured/Lua/RML usage transactionally; it gets a new stable
Message identity when other named references remain, while demoting the sole remaining usage preserves
the existing stable identity. Existing target work is only copied to a newly independent local Message
when the author explicitly selects the disclosed locale/content drafts, and every copied target becomes
Needs review. Merging an independent local or named Message into a named Message requires an explicit
per-locale choice wherever both identities carry differing target work, so no translation is silently
lost. Record duplication keeps named references as references while duplicated local structured ownership
derives an independent Message identity. Named-key rename similarly updates all recognized structured
named references, managed `Text.msg` calls, RML `<nt-tr key>` references, and typed Message Property
values without retaining an old-key alias. Human material edits through the Localization workspace create current Human + Needs review
content; reviewing unchanged AI content preserves AI origin. Accepting an unchanged target against a
new source fingerprint advances freshness without changing review. `/localization` remains the
`project:localization` logical manual save unit even though its physical file set is the derived
`i18n/` fragments above. Language, explicit Message, Usage-note, tracking, target-translation, and
localized-Asset edits therefore commit atomically through the same revisioned Project Workspace
transaction/recovery path as other tracked project content. `traits.yaml` owns the self-contained Trait contracts;
there is no top-level identity Property fragment. `editor.yaml` contains exactly collaborator-visible
`chapters`, `tags`, and `recordMetadata`, including collaborator-visible Trait color metadata.
These three tracked owners use restricted YAML, parsed into the existing strict Project schemas.
Trait mapping keys must exactly match each declaration's semantic `id`. The manifest may omit
`entrypoint` or `undefinedInteractionProgram` only when their effective value is `null`;
explicitly authored nulls survive unrelated saves. Empty chapter records/assignments, tag records,
and record-metadata tag lists may be omitted because their source defaults are empty collections;
other identity and behavioral fields remain explicit. The YAML writer preserves comments and
unchanged explicit fields through revision-safe selective saves.

For canonical YAML owners, the shared workspace writer parses the current document and applies
localized changes to its nodes. Unchanged fields retain their authored comments, explicit defaults,
and mapping order. The native comment-aware writer also inserts or removes entries in
single-line, unannotated YAML flow mappings without rewriting their peers, allowing repeated
record-metadata updates; annotated or multiline flow mappings still fail closed. Sequence comments
follow unique stable item IDs through reorder/insert; a
commented sequence without an unambiguous correspondence fails rather than attaching a note to a
different item. An explicit record identity rename carries its original YAML source (and Layout
companions) to the destination, including matching `editor.yaml` record-metadata annotations.
Changing the record's own `id` during a safe identity move does not produce a destructive-comment
impact. Duplication deliberately starts from new, comment-free source. The writer reports affected comments
with their physical source paths for the centralized editor confirmation dialog; it does not itself
present confirmation UI. CLI entity deletion includes discarded-comment details in both dry-run and
commit results without requiring interactive acknowledgment. The editor's shared pre-commit dialog
uses a read-only dry-run and physical fresh-source check instead of resident cached YAML. A Keep
decision retains an annotated explicit default even if sparse encoding would normally remove it;
Remove drops only the reviewed stale annotations. A source revision change after confirmation must
be reviewed again rather than accepted under the prior approval.

Structural command Undo/Redo retains deleted YAML source templates for recreation, filling only
missing nodes; annotations still present in current source take precedence over historical ones.
The exact committed source text is retained outside the normalized Project for resident snapshot
adoption. Before editing an existing YAML document the writer checks its exact-byte source revision,
including comment-only changes, and refuses stale writes. The active editor session may reconcile
and retry nonoverlapping semantic changes using the established external-conflict machinery; invalid
external YAML is not overwritten. Ordinary non-YAML source ownership and transactional target CAS
remain unchanged.

Stage and Composition sources use `records/stages/<id>.yaml` and
`records/compositions/<id>.yaml`. Like other records, they have an ID, label,
and `data`, with the family-specific `data.kind` inferred. Stage `data.space`
selects `canvas-2d` or `world-3d`; `data.nodes` holds the ordered node tree.
A Canvas group can set `flatten: true` with an optional `gridMesh` containing
`columns` and `rows`, and an optional `flattenMaterialApplication` for the
group's composited output. Composition `data.nodes` holds a reusable node tree. Node `composition` and
asset/layout references use bare IDs. Rooms may declare `data.stages` as an
ordered sequence of `{slotId, stage}` mounts. No numeric stacking field is
admitted. Absent mounts retain the existing Room source representation; an
explicit empty mount list is distinct from absence. Compilation retains these
records and their ordered mounts in the compiled Project. Spatial dependencies
are validated using the Feature Contract Graph; package inclusion follows its
declared resource closure. A player without spatial-3d support rejects a
Project that requires that feature, even when its package was produced by a
headless compiler. A mounted Stage Node is identified by its Stage record and node
path. Phase 1 viewport editing targets direct Stage nodes. Composition children
retain their Composition record and instance path for inspection and selection,
and viewport editing of those children is read-only.
Focused Room previews report that authored mounts are unavailable until Stage
realization is wired into that preview mode.

In the editor, create a Stage or Composition using its Project Explorer category.
The Stage wizard selects Canvas 2D or World 3D and initializes an output camera.
In Stage Edit, the Layers panel can add root and child nodes, including groups,
images, Composition instances, and World 3D box/plane meshes. Image creation
preserves the asset aspect ratio; an optional longest-edge size controls its
initial bounds. Output camera nodes and their ancestors cannot be removed by
the node removal control. The Composition editor supports basic editing of its
own reusable tree; its instances are previewed in a Stage. These edits participate
in native authoring, Undo/Redo, and the owning record's Save unit.

Room > General > Stages manages the explicit mount list. Choose a Stage and add
it; the same Stage can be mounted more than once under distinct slot IDs. Move
mounts earlier or later to change bottom-to-top presentation order. Removing a
mount does not delete the referenced Stage. Removing the last mount retains an
explicit empty stack; **Use traditional Room** removes the mount list and
restores implicit Canvas presentation without discarding legacy Room fields.
Use Play to inspect the combined presentation until Phase 2 unifies the Room
viewport with native Stage editing.

Room and Map records use `records/rooms/<id>.yaml` and `records/maps/<id>.yaml`. Their
restricted YAML omits the redundant `data.kind`; statically typed collection and registry
references use bare IDs, while owner-qualified discriminators remain explicit. A scalar `always` expands to
the default Condition. The shared source codec applies declared recursive omissions,
including absent Room `background` or `lifecycle`, and absent Map `presentation` objects.
Partial objects inherit only explicitly approved defaults. Non-default presentation,
geometry, views, exits, and gameplay conditions retain their semantics. `null` stays
distinct from omission except where the field declares a null source default. Selective
saves preserve unchanged explicit values and YAML comments. IDs still match filenames.

Characters and Interactables use `records/characters/<id>.yaml` and
`records/interactables/<id>.yaml`.
Character source omissions are based on the schema's typed
dialogue/profile/pose/appearance/animation and initial-world-state defaults—not on
the editor's initial named Profile, Pose, Expression, or other placeholder data.
Character YAML must explicitly author `data.defaults.profileId` and
`data.defaults.expressionId`; the normalized editor choices `stage` and
`neutral` are not inferred from omitted source. Required
Profile/Pose/Layer IDs and heterogeneous `kind` discriminators remain authored. An
Interactable Definition's `stackable` and `stackLimit` remain explicit gameplay policy,
while empty visual presentation, Features and Inventories may be omitted. Feature-level
empty Traits, local and default Properties, and Inventories have exact empty-array defaults;
Character-local Properties and Interactable definition-default Properties must never be
conflated. The source codec keeps single-target reference IDs compact without collapsing
polymorphic Composition resource values. Optional Properties and explicit nulls
retain their normalized meaning; the generated Agent Kit lists every permitted omission.

Verbs and Interaction Rules use `records/verbs/<id>.yaml` and
`records/interactions/<id>.yaml`. Their redundant `data.kind` is inferred from the family.
Typed refs such as `verb: inspect`, `trait: inspectable`, or a variable referenced by
a Command use bare IDs; exact Interactable Instance references likewise use bare IDs.
Owner-qualified Feature subjects preserve their discriminators. Only a typed Condition
accepts scalar `always`; arbitrary strings and subject/Command variants do not.

Absent empty Verb slots/binding order/Offers and empty Interaction Rules are constant
defaults; named slots and their order still matter whenever present. Availability,
rule Guard and empty completion programs have explicit semantic defaults listed in the
generated Agent Kit. Rules may omit `offer` for `null` (no discovery) and `priority`
for `0`, but nonzero priorities and Offer `rank`/`primary` choices are preserved.
An absent Offer cannot prevent directly submitting a completed command. A false winning
Offer Condition suppresses discovery without reverting to a broader Offer; a failed
rule Guard permits structural-tier fallback. Programs with `outcome: unhandled`
must preserve that value so the rule-to-Verb-to-Project-to-engine fallback chain is
unchanged. Command sequence, IDs, Condition/Command union discriminators, and
meaningful explicit source fields survive edits and revision-safe saves.

Other records live under `records/<collection>/<id>.yaml`; Layouts instead live under
`records/layouts/<id>/layout.yaml`. IDs are canonical file identity and must match the stored record
ID. Unknown `records/` collection directories and noncanonical record paths are structural errors.
Missing known collection directories mean empty collections.

### Canonical structured YAML

The restricted profile admits YAML 1.2 finite JSON-compatible scalars only.
YAML 1.1 directives, nonfinite numerics, and unknown keys (including keys
named like JavaScript inherited properties) are rejected. Statically typed
Asset references inside Material texture dictionaries and Layout dependency
metadata/selectors use bare IDs. All statically single-target references, including those
in Project manifests, Typography and localized Asset mappings, use bare string IDs;
explicit nulls on nullable reference fields remain null. Physical single-target reference
wrappers are rejected. The normalized model retains typed wrappers, including in
Archetype arbitrary-JSON override values whose destination types are not statically
declared by the override schema. Composition resource values retain their explicit
collection discriminator because a bare string represents a literal string.

Every `TextContent` in Project YAML uses one of these forms, including text in nested
commands and Stage Node attachments.

| Authored value | Meaning |
| --- | --- |
| `"Read [1]"` | Literal inline text, including brackets |
| `{ text: "[b]Read[/b]", markup: active-text }` | Inline ActiveText |
| `{ localized: intro.greeting }` | Named Message |
| `{ lua: "return 'Read'" }` | Lua expression, unavailable for Stage Text |

Localized messages and Lua expressions default to plain text. Add `markup: active-text`
to opt into BBCode. Include `additionalDependencies` alongside `lua` only for a nonempty
`targets` list. Explicit `markup: plain`, inline mappings without `markup: active-text`,
and nested `source` wrappers are invalid. The normalized Editor and compiler model
retains `source.kind` and `markup`. Diagnostic and patch pointers address its
`source/text`, `source/key` or `source/source` leaf even when the YAML value is a scalar.

Full Project Copy / Save As starts from the original YAML source documents,
retaining comments, authored key ordering, and unchanged explicit defaults.
Selecting a previously nondefault value's declared omission default instead
writes sparse source. Entity rename emits nonblocking notices for distinct-token
old-ID mentions in surviving YAML comments without rewriting their prose.

All Projects and records require `.yaml` for every structured owner, including localization chunks.
Legacy `.json` Project records, Layout metadata, and localization owners are rejected rather than
read, retained, or migrated. This does not affect compiled runtime JSON, the transport
`ntproject.json` manifest, or unstructured data Assets.

The YAML Variable source omits the redundant `data.kind: variable`. `data.nullable` may be
omitted for `false`, and `data.scope` for `global`; `id`, `label`, `data.type`, and `data.value`
remain required. These source omissions are expanded through the existing strict Variable
schema before authoring validation. Explicit `null` is distinct from omission and is subject
to the Variable type/nullability semantic checks. The YAML profile rejects duplicate keys,
aliases, anchors, merges, explicit tags, multiple documents, ambiguous unquoted scalar values,
and non-string mapping keys; quote strings that resemble booleans, nulls or numeric values.

The shared per-file codec uses a document-aware YAML writer for selective Variable edits. It
keeps untouched keys, explicitly authored defaults, and attached comments, and leaves the
physical bytes of an unaffected YAML file unchanged. Physical source hashes remain exact-byte
revisions; effective Variable data remains the normalized `AuthoringProject` value. The
generated `records/variables` Agent Kit reference describes the sparse YAML source shape and
provides a schema-checked minimal example. Feature Lab source conversion is tracked separately in #468.

File-backed Layout channels are `layout.rml`, `layout.rcss`, and `layout.lua` beside `layout.yaml`.
The persisted Layout YAML selectors use `sourceMode: "file"`, `sourceMode: "asset"` for RML/RCSS only,
or `sourceMode: "none"` for Lua; source text is not duplicated in `layout.yaml`. Layout Lua Asset
sources are obsolete. Workspace assembly reads a `file` Layout companion into the semantic inline
Layout source used by compiler/editor consumers while retaining the companion file as the authoritative
physical source. During creation, the native working Project validates staged Layout
companions before they exist on disk. An atomic Layout Save publishes the YAML and
companions together, then admits the new physical text sources to the live native
analysis inventory without waiting for a filesystem watcher event. Undo/deletion
must revoke their source membership.

Author-managed Lua and shader source use real Project source roots: Lua lives beneath `scripts/` and
shader stages/includes/interface files live beneath `shaders/`. These freeform source trees are not
record collections and files may exist without a semantic record owner. Their normalized Project-relative
paths are their source identity; the editor Files view and quick-open/search surfaces use those paths
without introducing hidden authored file IDs.

Script Module file sources use `{ "kind": "project-file", "path": "scripts/...lua" }`. Their paths
are safe project-relative `scripts/` paths and remain `project-file` sources after workspace assembly;
the file bytes are read through the Project source authority when analysis, compilation, preview, or
localization requires them. Persisted `inline-lua` Script Module source is rejected.
New Script Module records default to `scripts/<id>.lua`. The CLI and editor seed a missing default
file with `return {}` in the same transaction as the record. Existing Lua files retain their contents.
Open the Lua file from the Script Module editor or the Project Files view.
File presence never grants autorun behavior. `bootstrapModule` names the one Script Module imported synchronously in each
fresh Project VM.

Editor source-file mutation is path-identity based and main-process owned. `scripts/` and `shaders/`
support source creation and freeform folders. Source writes use the exact persisted content hash as a
compare-and-swap boundary. Rename/move commits physical source writes/deletes together with any
NovelTea-owned semantic path repairs and recognized project-local shader-include rewrites through the
workspace transaction journal. Folder moves apply one batched descendant path rewrite. Referenced
delete refuses the operation and reports usages rather than deliberately committing broken semantic
references. Generic Files operations do not move structurally owned Layout companion source.

External source changes retain path identity: deletion plus creation at another path is not inferred to
be a rename. Clean editor buffers adopt changed bytes; dirty buffers retain local bytes and record the
external revision for explicit conflict resolution. Missing externally deleted typed shader/source
usages are diagnosed. Source additions/removals/content changes also invalidate the author-facing Files
and search snapshot without making freeform helper/include files semantic records.

Assets remain complete Asset records in `records/assets/`; their project source bytes remain at the
explicit Asset source path, normally under `assets/`. Project-local `workflows/` is owned by the
ComfyUI workflow service and is not AuthoringProject input.

Privileged editor reads do not treat those stored source paths as renderer capabilities. The Electron
main process resolves Project-scoped access from the current opaque `projectSessionId` and admitted
Asset identity. Original Asset access accepts only normalized forward-slash paths beneath `assets/`,
canonicalizes the Project root and target with realpath, allows symlinks only when their real target
remains beneath the canonical Project root, requires a regular file, and verifies admitted size and
SHA-256 revision. Project-relative lexical escape, alternate/backslash spellings, symlink escape,
non-regular files, stale sessions, and changed source identity fail closed before bytes are published.

YAML writers emit UTF-8, LF, two-space indentation and deterministic new-node ordering while
preserving comments and explicit values on existing source. Workspace reads, resident reconciliation,
and selective/full projections use the shared per-file source codec
(`editor/src/shared/project-workspace/project-workspace-source-codec.ts`). `projectWorkspaceFile`
projects one source owner; `projectWorkspaceFiles` enumerates canonical paths using that projection.
Affected-file planning retains logical ownership, and transactions enforce exact source revisions.
Lua/RML/RCSS/shader/Asset bytes retain their independent source ownership. Comment-only edits advance
physical revisions without invalidating unchanged semantic products.

Every authoritative file has an exact-byte `sha256:<hex>` revision; expected absence is `absent`. Cold
workspace admission may obtain decoded text and its exact-byte revision in one filesystem read.
That revision identifies the bytes actually admitted, not a proof that disk remained unchanged
later; containment checks and fresh transaction/publication proofs remain independent. Revisions
are never computed from decoded or re-encoded text, which could change BOM or invalid UTF-8 bytes.
The aggregate workspace revision hashes the sorted path/revision inventory, but Save and Save All use the
selected logical save units' exact files plus their exact changed JSON paths as the concurrency
boundary. An unrelated file change does not block a scoped save, and a disjoint change to another
field inside the same physical record is preserved by rebasing selected paths over the newest disk
fragment. Logical owners that share `editor.yaml` are likewise merged by owned JSON paths so a
chapter save preserves independently changed tag or record-metadata data.

NovelTea tracked writers serialize through `.noveltea/transactions/.writer-lock/`. Multi-file saves
and structural operations stage recoverable before/after blobs and a
`noveltea.workspace.transaction` version-1 manifest before replacing targets. Journal state advances
through `prepared`, `writing`, `committed`, or `rolled-back`. Project open recovers interrupted known
states before assembly; an unknown target state or malformed journal is retained and blocks mutation
with `WORKSPACE_TRANSACTION_RECOVERY_CONFLICT`. A live, unverifiable, or malformed lock owner fails
closed with `WORKSPACE_BUSY`. Reclaiming a proven-dead owner first acquires the exclusive
`.writer-lock-reclaim` guard, revalidates the stale owner token and process liveness, then atomically
renames the stale lock to a unique `.writer-lock.claimed-*` path. Only that claimant may recover
journals while the active lock path is absent; competing reclaimers or writers return `WORKSPACE_BUSY`.
The claimant publishes its new owner before deleting the claimed stale directory and reclaim guard,
and every removal verifies the expected owner token.

## Local state

`.noveltea/` and `dist/` are ignored via the root-scoped `/.noveltea/` and `/dist/` `.gitignore`
rules. Optional
`.noveltea/editor/state.json` uses `noveltea.editor.local-state` version `3`; it stores recovery,
export identity, workbench, explorer, bottom panel, tab state, and drafts. It never duplicates
tracked organization fields. On open, `ProjectWorkspaceService` composes those ignored fields with
tracked `editor.yaml` chapters/tags/recordMetadata into the internal `AuthoringProject.editor` state;
callers that need project content receive the complete composed editor state separately from the
editor-free content projection. Missing, corrupt, or unsupported local state is discarded; it cannot
repair tracked source. Recovery is scoped per logical save unit: each dirty recovery entry stores only
the exact physical baseline revisions for files that unit depends on. There is no root
`workspaceRevision` in local editor state. On reopen, NovelTea checks only those recovery-dependent
files; a changed dependency reopens that unit as conflicted until Use Disk or Keep Mine resolves it,
while unrelated tracked-source changes do not invalidate the recovery entry. When one successful save
changes a physical file shared by another dirty logical owner, the remaining recovery entry advances
to the newly committed exact revision before local state is persisted. Local-state writes neither
rewrite tracked `editor.yaml` nor adopt tracked-file revisions that the active workspace session has
not reconciled. Tracked organization and ignored local/session state are persisted independently, and
ignored local/session changes do not change in-memory or on-disk workspace identity.

New projects create `records/`, `scripts/`, and `assets/` but do not add placeholder files. The
`shaders/` root is author-managed source as well and may remain absent until custom shader source is
created. Editor and
CLI creation use one transactional service: it stages and validates the complete workspace before
activating a new destination path that does not exist. Every existing file, directory, or symlink is
rejected, and paths containing spaces are supported. The editor's Browse action selects a parent
directory and derives a new child directory from the project name.
When `.gitignore` is absent, creation and Save As create it with `/.noveltea/` and `/dist/`; an existing file is
user-owned and preserved exactly. Save As reports a warning when that existing file does not mention
`.noveltea` or `dist`, leaving the user to choose the appropriate ignore rule. Save As
targets a project root and writes `project.yaml`; it carries tracked baseline, local editor state,
dirty-only asset bytes, and separately-owned workflows, while excluding generated agent/build/cache,
transactions, and trash state. A non-empty destination may contain unrelated user files, `.git`,
documentation, workflows, or unrelated assets, but Save As rejects any pre-existing NovelTea-owned
canonical source/state namespace (`project.yaml`, `traits.yaml`, `i18n/`, `editor.yaml`,
`records/`, `scripts/`, `.noveltea/transactions/`, or `.noveltea/editor/`). It also
fails if an exact Asset source destination is already occupied. Save As therefore never silently
merges stale records, Layout companions, Script Module sources, local transaction/recovery state, or
unrelated bytes at an Asset path into the copied project.

## Portable Project bundle

`.ntproject` is the portable editable-Project transport and is independent from runtime-only `.ntpkg`.
Its current compatibility boundary is `noveltea.project.bundle` version `1`. Export writes a
deterministic ZIP containing `ntproject.json`, every canonical tracked workspace file, every referenced
Asset source byte file, and Project-owned `workflows/` files. The manifest records the current Project
Workspace identity/version, Project identity/name, and one sorted exact file inventory with byte size
and SHA-256 for each Project-owned payload file. Archive entry metadata is fixed rather than copied
from local filesystem timestamps or permissions.

The bundle never carries `.noveltea/`, `dist/`, VCS metadata, `.gitignore`, agent bootstrap files,
transaction/recovery state, caches, or unrelated workspace files. Import rejects malformed ZIP
structure, unsafe or duplicate paths, non-regular entries, unsupported bundle/workspace identity or
version, malformed/noncanonical manifests, undeclared or extra authoring files, size/hash mismatches,
and an invalid contained Project Workspace. Import assembles into a sibling staging directory,
reconstructs the exact current Project-owned inventory from the opened Project, and atomically activates
only a destination that still does not exist. A successful import is therefore an ordinary current
Project Workspace with no special post-import representation or compatibility mode.

Desktop handoff uses that same importer. Installed editors associate `.ntproject` with NovelTea and
normalize both operating-system file-open delivery and the custom protocol into one pending import
request. Website handoff uses the fixed form
`noveltea://import?url=<encoded-https-ntproject-url>&sha256=<64-hex-digest>&name=<optional-name>`.
Only credential-free HTTPS artifact URLs ending in `.ntproject` are admitted. Remote content is
streamed into temporary storage with a 512 MiB hard limit and SHA-256 verification before the
portable-bundle validator sees it. The temporary download is never activated directly.

Every desktop handoff is confirmation-only until the renderer supplies a Project name and a new
destination directory. The import dialog pre-fills those values using the artifact name and the same
default Project location used by New Project, but neither a local file-open nor a remote protocol URL
may silently create a workspace. After validation and atomic activation, the editor opens the imported
Project through the ordinary Project-open/session path. A confirmed name change is applied while the
validated bundle is still staged, so the activated workspace has the user-selected Project name.

## Headless CLI editing boundary

The TypeScript Node reference CLI uses `noveltea [--project <project-directory>] [--json]
<command> ...`. Without `--project`, it walks upward from the current directory and selects the
first `project.yaml`. Finding a malformed NovelTea manifest, the wrong workspace schema identity,
or an unsupported workspace version stops discovery at that directory; discovery never falls
through to a parent project and never considers retired manifest names. `--project` is an explicit
project-root override and is validated by the same workspace-v1 rules.

Ordinary agent edits are direct edits to tracked YAML, Lua, RML, and RCSS source files. Managed
localizable Lua/RML edits are followed by `noveltea localization sync` and then `noveltea validate`;
all passive discovery remains read-only. Semantic commands are reserved for operations that need
project-wide graph or transaction semantics: `localization sync`, `localization reconcile`,
`localization view`, `localization accept`, `localization review`, `entity create`, `entity rename`,
`entity delete`, and `usages`.
`localization view` is read-only and joins normalized target records with current source/guidance and
derived workflow status; `localization accept` and `localization review` are independent revisioned
mutations. `localization sync --dry-run` reports the deterministic tracking plan
without writing; normal sync commits only localization tracking through the Project Workspace
revisioned writer and never rewrites the source file merely to store identity. `localization
reconcile` is read-only when producing a plan; `--apply` consumes a JSON plan/resolution object whose
expected workspace revision and reconciliation fingerprint must still match before the normal Project
Workspace writer transaction may commit the affected canonical `i18n/` fragments atomically. Stale plans are recomputed/reported and
never overwrite a newer editor or CLI decision. `entity create` uses the same authoring record defaults as the editor and does not provide a generic Asset
creator. Rename/delete source-reference policy comes from the shared dependency graph: recognized
rewriteable references are rewritten on rename, exact manual references block rename, possible
lexical references require `--allow-possible-source-references`, and delete still requires `--force`
for exact blockers independently of the possible-reference acknowledgement.

`--dry-run` performs discovery, assembly, graph/source preflight, and file projection without writing
tracked or ignored project files. If a pending transaction would require recovery, a dry run fails
closed instead of changing journal state. Non-dry-run semantic mutations persist through the same
workspace transaction service used by editor structural writes.

`noveltea validate` uses the shared authoring compiler/validation and dependency/source-analysis
pipeline. Incremental parsed-source, validation, dependency, and source-analysis reuse belongs to the
live resident Project owner and is never persisted as a Project Workspace checkpoint. A cold owner
reconstructs those semantic products canonically unless it is rehydrated from a RAM-only portable
Project snapshot retained by the daemon.

Clean disk validation may publish only a narrow exact-result cache under
`.noveltea/cache/authoring/current.json`. That file contains the exact physical Project manifest,
the validation semantic key, and canonical CLI/editor diagnostics/result. Physical entries bind the
relative path, native source identity, byte size, and exact nanosecond mtime, while conservative
discovery covers the normal `records/`, `scripts/`, and `i18n/` source families plus authoritative
Workspace/Asset paths. The semantic key binds the NovelTea/CLI build, Workspace/authoring schema,
compiler/runtime identity, and validation profile/options/configuration. Exact reuse is admitted only
when both the semantic key and physical authority still match; same-path replacement with restored
size/mtime therefore misses because its native source identity changed. A miss does not attempt partial
persistent semantic reuse.

Cache publication is optional restart acceleration after foreground correctness. Resident daemon
validation retains an exact result in native memory and publishes it only from idle maintenance;
clean editor/no-daemon validation starts best-effort publication without waiting for it. Corrupt,
missing, incompatible, stale, unsafe, or unwritable cache state falls back to normal canonical
validation and never changes diagnostics. No authoring-cache `generations/` tree, parsed-source
artifact, validation-contribution artifact, dependency contribution, source-analysis checkpoint, or
resident generation identity is part of the production Workspace persistence contract.

Projects with authored Shaders or Materials also run shader readiness for `glsl-330`, `essl-300`, and
`metal` through the standalone `noveltea` native tooling boundary. The retired
`noveltea-editor-tool` executable and standalone released shaderc process are not part of the current
workspace/toolchain contract.

In `--json` mode, expected successes and failures emit exactly one compact JSON object plus one LF on
stdout and keep stderr empty. The envelope always includes `success`, `exitCode`, and `diagnostics`;
diagnostics are deterministically ordered and carry stable code/path/message fields plus source
location when available. Exit codes are `0` success, `2` CLI usage, `3` workspace/discovery, `4`
semantic/preflight, `5` mutation/concurrency, `6` native shader-tool failure, and `70` unexpected
internal failure. See `../CLI.md` for the permanent public command/protocol contract and
`PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md` for editor/external reconciliation semantics.
