# Editor Libraries and Components

Which library to use for each job in the editor, and the rules for adding another. Versions are in
`editor/package.json`.

## What to use

| Need | Use | Notes |
| --- | --- | --- |
| Buttons, dialogs, menus, fields | Components in `editor/src/renderer/components/ui/` | shadcn components on Base UI primitives |
| Icons | `lucide-react` | Other icons only for things it does not cover |
| Classes | Tailwind and the `cn` helper (`@/lib/utils`) | |
| Renderer state | Zustand | See [State](#state) |
| Pages | TanStack Router, in `editor/src/renderer/routes/` | Most screens are workbench tabs, not routes |
| Shortcuts | TanStack Hotkeys | See [Hotkeys](HOTKEYS.md) |
| Runtime validation | Zod | See [Validation](#validation) |
| Code and text files | CodeMirror 6, through `components/source/SourceEditor.tsx` | Languages, themes and diagnostics are set up there |
| Resizable panes | `react-resizable-panels` | `editor-preview-split.tsx` for an editor with a preview |
| Moving workbench tabs | `@dnd-kit` | Other drags use browser events, such as Project Explorer and the Stage tree |
| Long lists | `@tanstack/react-virtual` | See [Long lists](#long-lists) |
| Node graphs | `@xyflow/react` | The Dialogue graph uses it |
| Animated UI | `motion` | Used only for focus transitions so far |
| Fuzzy search | `fuse.js`, through `editor/src/shared/project-search/` | |
| Terminal | xterm and `node-pty` | See [Terminal](TERMINAL.md) |
| UI translation | `i18next` and `react-i18next` | See [Localization](LOCALIZATION.md) |
| Tests | Vitest and Testing Library | Test behavior and pure models, not screenshots |

The Command Palette is `SearchSelectorDialog` with items from `command-palette-search.ts`, both in
`editor/src/renderer/workspace/`. It does not use `cmdk`.

Forms and tables use React state and the local components. No form or table library is installed.
`@tanstack/react-query` is installed and has a provider, but nothing queries through it. Do not start using
it without a reason to.

## Components

- Check `components/ui/` before writing a control. To add one, start from the shadcn version and keep the file
  close to it, so that later updates stay easy. Change the code that uses it, not the generated part.
- Put editor-specific components outside `components/ui/`.
- Do not import `@base-ui/react` directly in editors. Use or add a local wrapper.
- Give an explicitly composed `Select` its `items`. `check:select-contract` fails without them.
- Components with editor-wide behavior, such as Property tables and category lists, are listed in
  [Workbench behavior](workbench/WORKBENCH.md#shared-controls).

## State

- Zustand stores hold UI state and the renderer's copy of the Project. They never change the Project on their
  own.
- Every Project change goes through the command store and the native session. See
  [Editing Project data](workbench/WORKBENCH.md#editing-project-data).
- Do not add another application-wide state library.

## Validation

TypeScript types do not protect data that arrives at runtime. Validate it with Zod at these boundaries:
Project files, IPC requests and replies, preview messages, native tool output, saved sessions and tab state.
Keep schemas beside the boundary they protect, or in `editor/src/shared/` when several services use them. Do
not repeat schema rules in forms.

## Long lists

Use `@tanstack/react-virtual` for lists that can reach hundreds of rows, as Project Explorer, Problems and the
translation list do. Do not add it to short lists.

## Adding a dependency

Add one only if a current task needs it and nothing above covers it. It must:

- work with the existing components, not bring its own visual design
- leave tabs, panes and windows to the workbench, so no docking framework
- let Project changes still go through commands
- sit behind a local wrapper, so that editors do not depend on it directly
- run in Electron with Vite and React

Do not use a general canvas or WebGL library to preview game content. Previews come from the engine's Web build
or the shared authoring renderer; see [preview](preview/PREVIEW_AND_TEST_PLAYBACK.md).
