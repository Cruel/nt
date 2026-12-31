# Project Workspace format

A Project is a folder whose manifest is always `<project-root>/project.yaml`. This page describes the files in it
and the rules for reading and writing them. The schemas define the fields: `editor/src/shared/project-schema/` and
`workspace-manifest-schema.ts` in `editor/src/shared/project-workspace/`. The generated Agent Kit reference lists
what each record may omit.

Only the current format is read. Old JSON owners, a single-file Project and other manifest names are rejected.

## Files

| Path | Contents |
| --- | --- |
| `project.yaml` | Identity, settings, export settings, entrypoint, `bootstrapModule`, profiles, input actions, Inventories, Interactable Instances and the fallback Interaction program |
| `traits.yaml` | Trait declarations. Each key must match the Trait's `id` |
| `editor.yaml` | Shared organization: `chapters`, `tags` and `recordMetadata` only |
| `typography.yaml` | Typography settings, when present |
| `i18n/` | Localization; see [below](#localization-files) |
| `records/<collection>/<id>.yaml` | One record. The file name must match its `id` |
| `records/layouts/<id>/layout.yaml` | A Layout, with `layout.rml`, `layout.rcss` and `layout.lua` beside it |
| `scripts/`, `shaders/` | Lua and Shader source, identified by path. Files need no record |
| `speech/<audio-asset-id>.json` | [Speech timing](../../engine/ASSET.md#speech-timing) of an Audio Asset that sets `speechSidecar`. Strict JSON, without a version of its own |
| `assets/` | Asset bytes. The Asset record gives the exact path |
| `workflows/` | ComfyUI workflows, owned by that service. Not Project content |
| `.noveltea/`, `dist/` | Local state and output; ignored by Git |

- `traits.yaml`, `editor.yaml` and the five fixed `i18n/` files are required. A missing known collection folder
  means an empty collection. Unknown folders in `records/` and paths that do not match the ID are errors.
- The `interactableInstances` registry stays in `project.yaml`. It is not a record collection.
- Choices such as the selected export profile are local editor state, not Project content.
- Symbolic links must stay inside the Project. Escapes and cycles are refused.
- A file's presence never makes it run. Only `bootstrapModule` names the Script Module that starts automatically.

## YAML rules

Structured files use a restricted YAML 1.2 profile. `tools/project_authoring/yaml_codec.cpp` implements it, and
[ADR 0014](../../adr/0014-canonical-sparse-yaml-and-inline-text-icons.md) explains the choices.

- Only finite JSON values are allowed. Duplicate or unknown keys, aliases, anchors, merges, tags, multiple
  documents and non-string keys are rejected. Quote strings that look like booleans, nulls or numbers.
- A field may be omitted only when its schema declares a default. An omitted field, an explicit `null` and an
  explicit empty list can mean different things. For example, a Room without `data.stages` differs from one with an
  empty list.
- `kind` is omitted where the collection already implies it. Other discriminators stay explicit.
- A reference whose target type is fixed is written as a bare ID; an object wrapper is rejected. Where a
  bare string would be ambiguous, as in Composition resource values, the collection stays explicit.
- A Condition may be written as the scalar `always`.
- A Character must state its default profile and expression. The editor's initial choices are not source defaults.

Text uses one of these forms everywhere:

| Written as | Meaning |
| --- | --- |
| `"Read [1]"` | Literal text, including the brackets |
| `{ text: "[b]Read[/b]", markup: active-text }` | ActiveText |
| `{ localized: intro.greeting }` | Named Message |
| `{ lua: "return 'Read'" }` | Lua expression; not available for Stage Text |

Localized and Lua text is plain unless `markup: active-text` is added. `markup: plain` and nested `source` wrappers
are invalid. In memory the value is expanded, so diagnostics and patches point to `source/text`, `source/key` or
`source/source`.

## Writing files

- Writers change only the affected nodes. Untouched files keep their exact bytes, and untouched fields keep their
  comments, order and explicit defaults. New nodes use UTF-8, LF and two-space indentation.
- A value set back to its default is removed from the file, unless a comment is attached and the user keeps it.
- Comments on list items follow the item's stable ID when a list is reordered. If the match is unclear, the write
  fails rather than moving a comment to another item.
- Removing a comment in the editor needs the user's approval. If the file changes after that, approval is asked for
  again. CLI commands report the lost comments instead of asking.
- Renaming a record keeps its source, comments, Layout files and `editor.yaml` metadata. Old IDs mentioned in
  comments are reported, not rewritten. A duplicate starts without comments.
- A Speech Sidecar is rewritten as a whole, with its tracks in the order of the working content. It has no comments to
  keep. In the editor's document it is `/speech/<audio-asset-id>`; a file that is not valid is left out there and
  reported.
- Undo of a delete restores the original source, comments included. Comments in the current file win.

Revisions, the writer lock and transactions are described in
[external changes](PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md#transactions-and-the-writer-lock), and which paths a Save
writes in [Save units and recovery](PROJECT_SAVE_UNITS_AND_RECOVERY.md).

## Layout, Lua and Shader files

- `layout.yaml` selects `file`, `asset` (RML and RCSS only) or `none` (Lua only) with `sourceMode`. It never copies the
  source text. A new Layout and its files are saved together.
- A Script Module refers to a file with `kind: project-file` and a path under `scripts/`. Inline Lua is rejected. A
  new module gets `scripts/<id>.lua` containing `return {}`, unless the file already exists.
- The path is the identity. Moving a file or folder also rewrites references to it and Shader includes, in one
  transaction. Deleting a file that is still used is refused and lists the uses. Layout files move only with their
  Layout.
- A file that another program deletes and recreates elsewhere is not treated as a rename.

## Localization files

| File in `i18n/` | Contents |
| --- | --- |
| `project.yaml` | Source, default and supported locales, and `sourceLocaleLock` |
| `messages.yaml` | Explicit Messages, guidance and `structuredMessageIds` |
| `usage-notes.yaml` | Translator notes for single uses. The places a Message is used are derived, never stored here |
| `tracking.yaml` | Identity of text found in Lua and RML |
| `orphans.yaml` | Messages that disappeared but still have translation work |
| `locales/<locale>.yaml`, `assets/<locale>.yaml` | Translations and localized Assets; absent when empty |

All of them are saved together as the `project:localization` Save unit.

- Player-facing text stays in its own record. Its Message ID comes from the record, nested IDs and field, so
  editing the wording does not lose translations. `structuredMessageIds` keeps an ID when a refactor moves the text.
- IDs, labels, developer notes and file names are never localized just because they are strings.
- Once real translation work exists, the source locale is locked.
- A translation stores a fingerprint of the source it was made from. Missing and outdated states are calculated,
  never stored. Accepting an unchanged translation for new source text does not change its review state.
- Validation, preview and watching never write tracking data. Only `noveltea localization sync` does. Unclear
  matches are left for `localization reconcile`, never guessed.
- Merging, linking or relinking Messages never discards translations silently. Where both have work, the user
  chooses for each locale.
- Splitting one use from a shared Message creates a new ID, unless it was the only use. Copied translations need
  review again.
- Renaming a Message key updates every recognized use. No old-key alias remains.
- An adapter for an outside translation format (`editor/src/shared/localization-exchange.ts`) only passes records
  keyed by Message ID. It never owns IDs, storage, review state or matching.

## Local state

`.noveltea/editor/state.json` (`noveltea.editor.local-state`) holds view state, drafts, pending input and the Save
unit each edit belongs to. Unsaved Project content is **not** there; it is in the native checkpoint described in
[Save units and recovery](PROJECT_SAVE_UNITS_AND_RECOVERY.md). Local state never contains `chapters`, `tags` or
`recordMetadata`, which belong to `editor.yaml`. Invalid local state is discarded and never repairs tracked files.

## Creating and copying a Project

- Creation builds and validates the whole Project beside the destination, then moves it into place. The destination
  must not exist.
- `.gitignore` is created with `/.noveltea/` and `/dist/` when absent. An existing one is never changed.
- **Save As** copies the saved files byte for byte, then the local state, unsaved checkpoint, working files and trash
  needed for recovery. It leaves out `.git`, build output, caches and transactions.
- The destination must be an existing folder outside the Project, not a symbolic link, and without `project.yaml`,
  `records/` or `.noveltea/`. Other files may be there, after a warning, but none is overwritten or merged.
- If the Project changes during the copy, the copy fails and is removed.

## Portable bundle

`.ntproject` is an editable Project in one ZIP file. It is separate from the runtime package, `.ntpkg`.
`tools/editor_tool/tooling_native_project_bundle.cpp` writes and reads it.

- It contains `ntproject.json` (a file list with sizes and SHA-256 hashes), all tracked files, referenced Asset bytes
  and `workflows/`. It never contains local state, caches, `.gitignore`, version control data or unrelated files.
- The same Project always gives the same bytes.
- Import rejects unsafe or duplicate paths, special files, undeclared or changed files, other versions and invalid
  Projects. It builds the Project in a staging folder and moves it to a destination that does not exist yet.
- Opening a bundle from the desktop or a `noveltea://import` link always asks for a name and folder first. A link
  must point to an HTTPS `.ntproject` file without credentials and give its SHA-256. Downloads stop at 512 MiB and
  are verified before the importer reads them.

## Read more

- [CLI](../CLI.md): finding a Project, commands, dry runs and exit codes
- [Record guide](../../engine/OVERVIEW.md): what each record means
