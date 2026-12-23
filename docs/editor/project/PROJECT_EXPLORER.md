# Project Explorer

The left sidebar. **Project** mode lists records by collection, and **Files** mode shows the source files an
author manages.

## Main files

In `editor/src/renderer/workspace/`:

- `ProjectExplorer.tsx`: both modes, menus and dragging
- `project-explorer-store.ts`: view state
- `project-explorer-tree.ts`: the Project tree, and which collections open as one tab
- `project-files-tree.ts`: the Files tree
- `project-explorer-visible-rows.ts`: turns open branches into rows for virtual scrolling
- `collection-visuals.ts`: icon and color of each collection, shared with tabs

`editor/src/renderer/project/project-source-store.ts` holds open source files, and
`project-chapters-operations.ts` beside it edits chapters.

## What is stored where

| State | Stored in | Shared with collaborators |
| --- | --- | --- |
| Mode, expanded and hidden items, view options | `.noveltea/editor/state.json` | No |
| Chapters and their assignments | `editor.yaml` | Yes |

Neither reaches the game or its package. Hiding a collection never affects validation, references or search.

## Project mode

- Everything is sorted by label. **Empty Content** and **Hidden** come last.
- Assets, Tests and Variables open one tab for the whole collection. They have no child rows and cannot be put in
  chapters. The list is `collectiveCollections`.
- Hidden collections still work, under **Hidden**.
- A chapter is a folder for the author only, and a record can be in several. With **Organize by Chapter** on, a
  collection shows the chapters that contain its records. **Group Unassigned Items** adds **All** and
  **Unassigned**. Turning the option off keeps the assignments.
- Deleting a record drops its drafts and closes its tabs, and they do not go into Recently Closed. Otherwise an old
  editor could bring the record back.
- Rows show the highest diagnostic severity, and collections show counts. Both use one index per set of
  diagnostics, so do not scan diagnostics for each row.

**New Record** and a collection's **Create** open the same dialog
(`editor/src/renderer/wizard/new-entity/NewEntityWizardDialog.tsx`).

## Files mode

Files shows `scripts/`, `shaders/`, `assets/` and `layouts/`. It is not a file browser: records, Project YAML,
`.noveltea/`, caches and build output stay hidden. Layout files appear as `layouts/<id>/layout.<type>`, although they
are stored in the Layout's record folder. The renderer gets that path and permission to read the file, never direct
access to the folder.

- A source file's identity is its path in the Project. Opening it again focuses its tab, and **Open in New Tab** makes
  another tab for the same file.
- Scripts and shaders can be created, renamed, moved and deleted, also in folders. These are Project operations, never
  file system calls from the renderer.
- Moving a file updates everything that refers to it in the same transaction: Script Modules, Materials, shader
  includes, and Layout scripts. Moving a folder is one transaction.
- A file that is still used cannot be deleted. The editor lists the uses instead.
- Files under `assets/` and `layouts/` can be opened or shown, but not moved here.
- Built-in `engine:/` shaders are read-only and are not listed. **Customize Shader** copies one into the Project and
  points the Material at the copy in one transaction.

### Changes on disk

A file deleted in one place and created in another is not treated as a rename. References to a missing file stay
broken until the author fixes them.

An unchanged open file reloads from disk. If it also has unsaved edits, the edits are kept and the author chooses
**Use Disk** or **Keep Mine**. Saving checks that the file on disk is still the version that was opened.

Saving a record can add or remove Layout files without a disk event, so the list also refreshes when records change
and when Files opens. An older result must not replace a newer one.

## Following the active tab

Activating another tab selects the matching mode: Files for source files and single Assets, Project for other
records. This happens only when the active tab changes, so a mode chosen by the author stays.

With `followActiveTab` on, the tab's row is also revealed. Rows are revealed by index, because an off-screen row is not
in the DOM.

## Quick Open and search

Quick Open lists source files separately from records and matches the name and path. Search in Files also reads file
contents, including files nothing refers to. Search in Project covers records and their metadata. Both use
`editor/src/shared/project-search/`.

## Testing

`project-explorer.test.tsx`, `project-explorer-tree.test.ts`, `project-files-navigation.test.tsx` and
`project-chapters-operations.test.ts` in `editor/src/renderer/test/`.
