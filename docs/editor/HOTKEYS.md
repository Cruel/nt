# Editor Keyboard Shortcuts

How editor shortcuts are declared, dispatched, customized and routed into previews. The player's own Input
Actions belong to the engine and are not covered here.

The editor uses TanStack Hotkeys, and one registry holds every shortcut. Do not add `keydown` listeners or
switch tables for commands, native application menus, or hardcoded `Ctrl+...` labels. A control may still
handle its own local keys, such as Escape while dragging.

## Registry

`EDITOR_HOTKEYS` in `editor/src/shared/editor-hotkeys.ts` declares each command once, for the renderer,
Electron main, preload and tests. Look there for the current commands and default keys. Each entry has:

- a stable ID, such as `file.save`
- a category and a scope: `global`, `workbench`, `window` or `viewport-edit`
- a default key, optional alternates, or `null` for none. `Mod` is Command on macOS and Ctrl elsewhere.

`EDITOR_HOTKEY_POLICY_OVERRIDES` in the same file adds the owner (`renderer` unless set to `main`), whether
the command works in the Terminal, and whether the user can rebind it. Labels and descriptions are in the
`settings` translations.

### Add a command

1. Add it to `EDITOR_HOTKEYS`, with a policy if it needs one, and add its label and description to every locale.
2. Handle its ID in `dispatchEditorHotkey()` (`editor/src/renderer/hotkeys/editor-hotkey-dispatcher.ts`), or in
   `editor/src/main.ts` for a `window.*` command.
   - A `viewport.*` command also needs its action in `editors/stages/StageEditor.tsx`, and its ID in the lists of
     `StageViewportInputSurface.tsx`, `editor/src/shared/preview-protocol.ts` (`StageViewportShortcutEvent` and its
     check) and `web/widget.html`. Follow `viewport.toggleCameraPreview`.
   - Viewport toggles that already have a button, such as the grid, are in `editors/stages/StageViewportToolbar.tsx`.
3. Show its key with `useCommandHotkeyLabel()`, never with a fixed label.
4. Test it in `editor-hotkeys.test.ts` and `editor-hotkey-dispatcher.test.tsx`.

## Dispatch in the renderer

`EditorHotkeysProvider.tsx` registers the commands with the user's changes. Both its callbacks and the keys
forwarded from Electron main go through `dispatchEditorHotkey()`, which handles an event only once. It ignores
a key when:

- text is being composed (IME), or a control has already called `preventDefault()`
- the key is repeating, unless the command allows it (Undo, Redo and zoom do)
- a dialog or sheet is open. They use `ModalHotkeyScope`. Popovers do not block shortcuts.
- focus is in a hidden pane or in a group that is not active
- focus is in the Terminal, unless the command allows it
- the command is Undo or Redo and focus is in a text control, so that the control keeps its own history

Undo and Redo go to an active Hotspot Focus session before the Project's history.

`view.toggleBottomPanel` and `view.toggleTerminal` use `capture: true` to act before the focused control.
`view.toggleSidebar` replaces the sidebar component's own listener, which `AppShell` disables.

## Electron main

`installWindowShortcuts` in `editor/src/main.ts` listens to `before-input-event` for two reasons only: to run
`window.*` commands, and to forward shortcuts pressed inside a preview iframe, which the renderer cannot see.
Matching is in `resolveElectronMainHotkeyAction()` in the shared module, so React never enters main or preload.
Main also keeps `Menu.setApplicationMenu(null)`.

Two guarded IPC channels keep main up to date:

- `HOTKEYS_SYNC_OVERRIDES` sends the user's shortcuts.
- `HOTKEYS_SET_RECORDING` pauses interception while the user records a shortcut, so that recording F11 does not
  toggle full screen. Main clears it when the window loses focus or closes.

## Keys inside previews

Main identifies the focused iframe by its origin, path and session token, never by the selected tab
(`classifyPreviewShortcutFrame`).

| Frame mode | Used by | What main intercepts |
| --- | --- | --- |
| `edit` | Editing in the Stage, Composition and Room viewports | Bound keys with Ctrl, Meta or Alt, and function keys. Other keys reach the viewport first, so that flying and Space panning keep working |
| `passive-preview` | Character, Material, Typography and Model Asset previews | Bound keys with Ctrl, Meta or Alt |
| `interactive` | Everything else, such as Play, Layout, Dialogue, Scene and Preview mode | Nothing. The game gets every key |
| `unrelated` | Frames without a valid session | Nothing |

A preview sets its mode with `shortcutFrameMode`, and changes it with `set-preview-shortcut-mode`. A new preview
that takes no keyboard input should use `passive-preview`; otherwise editor shortcuts stop working while it has
focus.

Viewport tools match descriptors that the renderer sends in `StageViewportEditConfig.viewportShortcuts`. The host
overlay and `web/widget.html` both use them, so neither may hardcode keys.

## User changes

Changes are stored in the user configuration (`hotkeys` in the editor preferences), never in a Project:

- no entry: the default key and its alternates
- a key: replaces the default and all alternates
- `null`: no shortcut

Unknown commands, invalid keys and values equal to the default are dropped when loading. **Reset All Settings**
also resets shortcuts.

`editor/src/renderer/components/KeyboardShortcutsSettings.tsx` is the settings page. The rules are in
`validateEditorHotkeyBinding()` and `findEditorHotkeyConflicts()`:

- Outside `viewport-edit`, a shortcut needs a modifier or a function key.
- In `viewport-edit`, single keys are allowed. Space and Escape are reserved, and keys used for flying show a
  note.
- `viewport.cancel` cannot be changed.
- `global` and `window` conflict with every scope. `workbench` and `viewport-edit` conflict with each other.
