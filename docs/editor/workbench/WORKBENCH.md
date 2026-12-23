# Workbench Behavior

How tabs, navigation, panels, diagnostics and controls behave in every editor. Read the section you are
changing. Start with the [editor guide](../OVERVIEW.md) for file locations.

## Navigation

All links between editors go through `navigateToWorkbenchTarget()` in
`editor/src/renderer/workbench/workbench-navigation.ts`. This covers diagnostics, settings sections, source
sections and record fields. Do not add window events or scroll callbacks for navigation.

- A tab is identified by its editor type and `resource.stableId`, so opening the same resource focuses the
  existing tab. Put the place inside the tab in the target, such as `settings.comfyui`, never in the tab ID
  or `stableId`.
- Mark a destination with `data-workbench-anchor="<target id>"`. If the destination must be revealed first,
  for example by switching category, also call `registerWorkbenchTargetHandler()`. A handler also receives
  targets below its own ID (`settings` receives `settings.comfyui`). It returns `true` only if it did the
  whole reveal; otherwise the workbench then looks for the anchor.
- An explicit target wins over restored tab state, so reveal it after the restore.
- The workbench scrolls to the anchor and can flash and focus it.

Tab builders are in `editor/src/renderer/workbench/editor-registry.tsx`.

## Tab state

Tabs keep scroll positions, selections, split sizes, graph views and similar state when the user switches
away or restarts.

- Save and restore it with `useWorkbenchEditorTabState()` (`workbench-tab-state.ts`). Each owner declares its
  `schema`, and state with another schema is ignored.
- A Project's tabs are restored only after it has been accepted, and a tab whose record is gone is dropped
  (`restoreProjectWorkbenchState()` in `workbench-model.ts`).
- A record tab's title follows the record's current label. The saved title is only a fallback.
- Collapsing a preview affects only that tab, but the preview size is shared by all editors. The tab menu,
  View menu and Command Palette all use `preview-visibility-command.ts`. Room and Layout tabs support it;
  other tabs hide the tab menu item, and the View menu item is disabled.
- A collapsed preview gives up its active lease, so it pauses like a hidden tab.

[Persistent editor hosts](PERSISTENT_EDITOR_HOSTS.md) covers editors and previews that stay alive while
their tab is hidden or moved.

## Bottom panels

`bottomPanelDefinitions` in `editor/src/renderer/workbench/bottom-panel-store.ts` lists the panels and says
when each one is available. Put visibility rules there, not in the panel component.

- Some panel IDs differ from their labels: `output` is **Activity**, `preview-events` is **Console** and
  `preview-trace` is **Trace**.
- If the selected panel is unavailable, the first available one is shown. The saved choice does not change.
- Panels for results, such as References or Package Export, appear only when there is a result to show.
- Command History, Shader Compile and Tooling need Developer Mode.

Console shows the engine's author-facing messages, including debugger changes. Trace shows its developer
stream. Do not add preview protocol traffic to Console, or a second log of debugger changes in the renderer.

## Diagnostics

- Ordinary Project errors and warnings belong in the Problems panel, not in summary cards inside editors.
  Editors may show source markers, whether a preview or test can run, and failures of their own operations.
- Record tabs and Project Explorer rows show the highest severity. Collection rows also show counts.
- Use `DiagnosticList` (`editor/src/renderer/diagnostics/DiagnosticList.tsx`) for every diagnostic list. It
  provides links, copying, grouping, virtual scrolling and the Explain and Fix menu items. Do not add Fix
  buttons to single rows.
- `resolveProjectDiagnosticTarget()` in `diagnostic-navigation.ts` turns a diagnostic path into a link. If a
  field has no target yet, link to the nearest section.
- Keep technical codes out of the main message. Problems shows paths only in Developer Mode.
- Grouping, sorting and severity filters change only the display. The tab badge and Fix All always use every
  error and warning.
- Native validation publishes its first stage at once, and the earlier results of later stages stay visible
  until the pass finishes. Only a complete pass allows actions that depend on it. A failed or skipped pass
  does not.
- **Explain** asks an external AI tool to investigate without editing. **Fix** may edit, and native checks
  still control its access. Prompts from Preview Diagnostics must not claim that Project files are broken.

Developer Mode is an editor preference, off by default. Ordinary work must never need it.

## Shared controls

- **Typed Properties:** use the Property Manager in `editor/src/renderer/components/properties/`. Owners adapt
  inheritance, reset and saving to it, but must not build their own Property table or value input.
- **Editors with a category list:** use `editor/src/renderer/components/CategorizedEditorLayout.tsx`, as
  Settings, Project Settings and Rooms do. Put a new setting in an existing category if one fits, and map
  its navigation target to that category.
- **Reset All Settings** restores every category after one confirmation. The Command Palette opens the same
  dialog through the `settings.reset` target.
- **Small images:** use [cached thumbnails](../IMAGE_THUMBNAIL_CACHE.md), never the original file.
- **Responsive layout:** editor panes and the bottom panel are Tailwind containers. Use container variants
  (`@xl:`, `@3xl:`) inside them, and viewport variants (`md:`) only for dialogs and the application shell.

[Tech stack](../TECH_STACK.md) says which component libraries to use.

## Editing Project data

Text and values must change on screen at once, without waiting for the native session. Decide which class
each control belongs to:

| Class | Use for | How it commits |
| --- | --- | --- |
| **N**, native field | A field with a stable path in a record | `useProjectField` or a `ProjectField*` component (`editor/src/renderer/commands/use-project-field.tsx`). It shows the change at once and sends it to the native session |
| **S**, semantic change | Lists, references, type variants and structure | One command for the whole change. Never split it into separate field edits or address items by array index |
| **F**, form or source buffer | Text or forms that commit together | Kept locally until Apply, Save, Create or another deliberate step |
| **O**, not content | Search, selection, zoom, playback, preview | Never changes the Project |

- Save, Undo and closing wait for pending edits. A failed edit must stay visible, and never be dropped
  silently.
- Invalid input stays editable and blocks saving for its owner only.
- An exact Instance field must be saved with the Room or Definition that owns it.

`editor/scripts/editor-control-coverage.json` records every editor route, module and control callback under
`editor/src/renderer/editors/`. When the check fails, choose the class of each changed control, test it, and
then update the file:

```sh
pnpm -C editor exec vp run check:editor-control-coverage
```

The check only counts callbacks, so it misses a control that replaces another of the same kind. Test N
fields with a delayed native reply, so that a control waiting for it is caught.
