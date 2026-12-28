# Editor

Start here for all work in `editor/`. This guide covers the editor's interface; the areas below have their own.

## Owns / does not own

Owns the Electron window's React interface: tabs, panels, navigation, record editors, shared controls, shortcuts,
diagnostics display, UI translation and the ComfyUI and Terminal tabs.

Folders: `editor/src/renderer/`, apart from the folders of the areas below, and `editor/assets/`.

Does not own:

- **Opening, saving, undo, recovery, IPC and Project files** (`editor/src/main/`,
  `editor/src/renderer/{project,commands,workspace}/`): [project guide](project/OVERVIEW.md).
- **Preview, Play and debugging:** [preview](preview/OVERVIEW.md).
- **Export:** [export and packaging](export/EXPORT_AND_PACKAGING.md).
- **What records mean, and their schemas:** [Project content](../engine/OVERVIEW.md).
- **The `noveltea` command:** [CLI](CLI.md).
- **Building the editor:** [build and distribution](BUILD_AND_DISTRIBUTION.md).

## How it works

The renderer shows the interface. Electron main owns files, processes and the native Project session, and the
renderer calls it through guarded IPC.

1. The user opens a record. A builder in `editor-registry.tsx` makes a tab, and the workbench finds its editor in
   `default-editors.tsx`.
2. The editor reads the Project from the Project store.
3. An edit goes to the command store and the native session. The screen shows it at once, and the native session
   accepts or rejects it.
4. Native validation returns diagnostics. Problems, tabs and the Explorer show them.
5. An editor with a preview gives its content to a preview host, which outlives the editor.

`routes/workspace.tsx` connects the workbench, menus, dialogs and Project operations.

## Main files

In `editor/src/renderer/`:

- `workbench/default-editors.tsx`: every editor type, its component and how it stays mounted
- `workbench/editor-registry.tsx`: tab builders
- `workbench/workbench-model.ts`, `workbench-store.ts`: tabs, groups and splits
- `workbench/workbench-navigation.ts`: links to a tab and a place in it
- `workbench/bottom-panel-store.ts`, `BottomPanel.tsx`: panels and when they are available
- `components/app-sidebar.tsx`: left sidebar, which holds the [Project Explorer](project/PROJECT_EXPLORER.md)
- `editors/<record>/`: record editors. Stage, Composition and Motion Track are in `editors/stages/`
- `components/ui/`: basic controls
- `components/`: larger shared controls, such as Properties, Conditions and Gameplay Commands
- `commands/use-project-field.tsx`: controls for Project fields
- `diagnostics/`: diagnostic lists and links
- `routes/settings.tsx`: editor preferences page, stored by `stores/preferences-store.ts`
- `wizard/new-entity/`: New Record dialog
- `i18n/locales/`: UI text

## Common changes

### Add or change a field in a record editor

1. For a new field, follow [the record change route](../engine/RECORD_CHANGE_ROUTE.md).
2. Choose how the control saves, using [the control classes](workbench/WORKBENCH.md#editing-project-data). Most
   fields use a `ProjectField*` component.
3. Add its text to every locale.
4. Mark it with `data-workbench-anchor`, and link its diagnostics in `diagnostics/diagnostic-navigation.ts`.
5. Update `editor/scripts/editor-control-coverage.json`.

### Author a Simulation Surface

Add the attachment to a Stage or Composition Node after creating a simulation-role Material. Enable
the pointer brush on a Simulation Surface or Reactive Spring, and supply explicit bounds when the
Node has no supported geometry. Use the Composition Contract to publish a local surface or
re-export a nested Composition's public surface. Apply those contract changes together. Stage Node
Material texture overrides can select an Image Asset, a local surface or a mounted public surface.
Use **Inject Stage impulse** in a Scene for a local UV impulse or a spring channel velocity kick.

### Add an editor or tab

1. Register the component in `default-editors.tsx`, with [mount and preview policies](workbench/PERSISTENT_EDITOR_HOSTS.md)
   if it needs them.
2. Add a tab builder to `editor-registry.tsx`. For records, also use it in `buildDefaultRecordTab()`.
3. Say what the tab saves in `project/save-unit-registry.ts`.
4. For a new collection, add its icon to `workspace/collection-visuals.ts` and its form to `wizard/new-entity/`.
5. Keep scroll and selection with [tab state](workbench/WORKBENCH.md#tab-state).
6. Update the control coverage file.

### Add a bottom panel

Add its ID and availability to `bottom-panel-store.ts`, its content to `PanelContent` in `BottomPanel.tsx`, and its
label to every locale.

### Other changes

- A shortcut: [Hotkeys](HOTKEYS.md#add-a-command)
- A Project setting: [Project Settings](project/PROJECT_SETTINGS.md#add-a-setting)
- An editor preference: `stores/preferences-store.ts`, then `routes/settings.tsx`
- Interface state remembered for each Project on this computer: its schema in
  `editor/src/shared/project-schema/editor-project-state.ts`, then `workbench/project-editor-state.ts`, which collects it

## Rules

- Change the Project only through commands. Never write Project files from the renderer.
- Never send Project paths to main. Send the Project session and record IDs. New channels use the
  [guarded IPC registrar](IPC_TRUST_BOUNDARY.md).
- Classify every control in `editors/` and record it in the coverage file. Show input at once, without waiting for
  the native session.
- Link between editors with `navigateToWorkbenchTarget()`, never window events.
- Show Project diagnostics in Problems, through the shared `DiagnosticList`.
- Use the controls in `components/ui/` and check [the library list](TECH_STACK.md) before adding one.
- Put stable text in all locales, as whole messages.
- In UI text, say **project**, **compiled project** and **runtime package** (`.ntpkg`). Show collection names such as
  **Rooms**, never internal `authoring-*` names.
- The editor draws its own menus. Do not add a native application menu.
- Ordinary work must not need Developer Mode.

## Testing

Tests are in `editor/src/renderer/test/`, named after the editor or feature.
Use `.test.ts` for Node tests of protocols, schemas, preload mocks and the widget VM harness.
Use jsdom for DOM interaction and canvas tests. Test inspector edits at the owning panel or component and use the
editor shell for behavior that depends on its wiring.
Cover schema-rule permutations in schema tests. Use representative editor flows to verify command
dispatch, Save ownership and Undo/Redo. For a held native acknowledgment, exercise one hold per
distinct ordering of edits and acknowledgments.

```sh
pnpm -C editor run typecheck
pnpm -C editor run test '<test-file>'
pnpm -C editor run check
```

`check` includes control coverage and the Select rules. Run `pnpm -C editor run build` after changing main, preload or
build files. For visible changes, try the editor with `pnpm -C editor run dev`.

## Read more

Interface:

- [Workbench behavior](workbench/WORKBENCH.md): navigation, tabs, panels, diagnostics, control classes
- [Persistent editors](workbench/PERSISTENT_EDITOR_HOSTS.md): what survives hiding or moving a tab
- [Libraries and components](TECH_STACK.md), [localization](LOCALIZATION.md), [thumbnails](IMAGE_THUMBNAIL_CACHE.md)
- [Project Explorer](project/PROJECT_EXPLORER.md), [Terminal and AI repair](TERMINAL.md),
  [ComfyUI](comfyui/WORKFLOW_IMPORT.md)

Project: [project guide](project/OVERVIEW.md) for the session, saving, recovery, validation and files

Preview and export: [preview guide](preview/OVERVIEW.md), [editing in a Stage viewport](preview/STAGE_VIEWPORT.md),
[export](export/EXPORT_AND_PACKAGING.md), [video plan (#866)](plans/VIDEO_AUTHORING.md)
