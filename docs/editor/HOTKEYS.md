# Editor Keyboard Shortcuts and Hotkeys

## Purpose

This document is the authoritative contract for keyboard shortcut definition,
dispatch, customization, Electron main-process interception, and cross-frame
preview routing in the NovelTea Electron editor.

The editor uses **TanStack Hotkeys 1.x** (`@tanstack/hotkeys@1.0.1` and
`@tanstack/react-hotkeys@1.0.1`) as its single shortcut authority. Do not add
parallel `window` `keydown` listeners, duplicate shortcut switch tables, native
Electron application menus, or hardcoded `Ctrl+...` UI shortcut labels.

Runtime player **Input Actions** remain a separate engine/Project subsystem and
are outside this document.

## Authoritative Declarative Registry

All editor keyboard shortcuts are declared in one shared module:
`editor/src/shared/editor-hotkeys.ts`. It uses TanStack Hotkeys'
`defineAppHotkeys` and augments `@tanstack/hotkeys`'s `Register` interface so
renderer, Electron main, preload, and tests share the same command IDs and
default bindings.

Each command declares:

- **Stable semantic ID** and **category** (`file`, `edit`, `view`, `window`, `viewport`).
- **Scope:** `global`, `workbench`, `window`, or `viewport-edit`.
- **Platform-adaptive default binding** (`Mod` resolves to `Meta` on macOS and
  `Control` on Windows/Linux), optional **declared alternates**, or `null`
  (unbound by default).
- **Execution owner:** `renderer` vs. `main` (`window.*` commands).
- **Policies:** `allowRepeat` (`requireReset: false`), `ignoreInputs`,
  `terminalAllowed`, `rebindable`, and localized `labelKey`/`descriptionKey`
  entries in the `settings` i18n namespace.

### Command Inventory

| Category | Command ID | Scope | Default (Alternates) | Notes |
| --- | --- | --- | --- | --- |
| File | `file.new` | `global` | `Mod+N` | |
| File | `file.open` | `global` | `Mod+O` | |
| File | `file.save` | `global` | `Mod+S` | Saves active tab save unit |
| File | `file.saveAll` | `global` | Unbound (`null`) | |
| File | `file.saveAs` | `global` | `Mod+Shift+S` | |
| Edit | `edit.undo` | `workbench` | `Mod+Z` | Repeatable; `ignoreInputs: true`; Hotspot Focus precedence |
| Edit | `edit.redo` | `workbench` | `Mod+Shift+Z` (`Mod+Y`, `Control+Y`) | Repeatable; `ignoreInputs: true`; Hotspot Focus precedence |
| View & Workbench | `workbench.closeActiveTab` | `workbench` | `Mod+W` | |
| View & Workbench | `workbench.reopenClosedTab` | `workbench` | `Mod+Shift+T` | |
| View & Workbench | `view.commandPalette` | `global` | `Mod+Shift+P` (`Mod+P`) | |
| View & Workbench | `view.toggleBottomPanel` | `global` | `Mod+J` | `capture: true`; terminal-allowed |
| View & Workbench | `view.toggleTerminal` | `global` | ``Mod+` `` | `capture: true`; terminal-allowed |
| View & Workbench | `view.toggleSidebar` | `global` | `Mod+B` | Owns sidebar toggle; `SidebarProvider` listener disabled |
| View & Workbench | `view.togglePreview` | `workbench` | Unbound (`null`) | |
| Window | `window.toggleFullscreen` | `window` | `F11` | Main-owned; terminal-allowed |
| Window | `window.toggleDevTools` | `window` | `Mod+Shift+I` | Main-owned; terminal-allowed |
| Window | `window.zoomIn` | `window` | `Mod+=` (`Mod++`, `Mod+[NumpadAdd]`) | Main-owned; repeatable; terminal-allowed |
| Window | `window.zoomOut` | `window` | `Mod+-` (`Mod+[NumpadSubtract]`) | Main-owned; repeatable; terminal-allowed |
| Window | `window.resetZoom` | `window` | `Mod+0` (`Mod+[Numpad0]`) | Main-owned; terminal-allowed |
| Viewport Edit | `viewport.select` | `viewport-edit` | `Q` | Transform (World3D) / Select (Canvas2D) |
| Viewport Edit | `viewport.move` | `viewport-edit` | `W` | |
| Viewport Edit | `viewport.rotate` | `viewport-edit` | `E` | |
| Viewport Edit | `viewport.scale` | `viewport-edit` | `R` | |
| Viewport Edit | `viewport.orientation` | `viewport-edit` | `T` | |
| Viewport Edit | `viewport.pivot` | `viewport-edit` | `V` | |
| Viewport Edit | `viewport.frame` | `viewport-edit` | `F` | |
| Viewport Edit | `viewport.cancel` | `viewport-edit` | `Escape` | Non-rebindable |
| Viewport Edit | `viewport.toggleCameraPreview` | `viewport-edit` | `P` | Replaced retired `CameraPreviewPreferences.shortcut` |

`CameraPreviewPreferences.shortcut` has been retired under the Single Current
Schema Version policy; unknown legacy fields are discarded by preference
normalization.

## Override Persistence (`noveltea.user-config`)

User customizations use TanStack Hotkeys' sparse `CustomHotkeys` shape
(`Partial<Record<EditorHotkeyId, HotkeyChord | null>>`, single chord):

- **Omitted key:** uses the declared default chord together with all declared
  alternates.
- **Stored chord string:** replaces the command's binding with that single user
  chord.
- **Stored `null`:** explicitly unbinds the command.
- **Resetting a command:** removes the key from the override map and restores
  the full default binding plus all declared alternates.

Overrides persist inside `ResettableEditorPreferences.hotkeys` in
`<NOVELTEA_USER_CONFIG_ROOT>/config.json` (`noveltea.user-config` V1). They are
never written to Project files or Project editor metadata.

Validation and normalization run at the shared preference and IPC boundaries
(`editorHotkeyOverridesSchema` and `normalizeEditorHotkeyOverrides`): unknown
command IDs, non-rebindable overrides, overly long/invalid chords, and entries
matching the command's single declared default are discarded. `hotkeys`
participates in `selectEditorPreferencesAreDefaults` and the editor-wide
**Reset All Settings** action.

## Renderer Architecture, Scopes, Focus, Repeat, and IME

- **Root provider (`editor/src/renderer/hotkeys/EditorHotkeysProvider.tsx`):**
  Mounts TanStack's `HotkeysProvider` at the application root with
  `EDITOR_HOTKEYS`, persisted `hotkeys` overrides from `usePreferencesStore`,
  the host platform from `window.noveltea.getAppInfo()`, and `defaultOptions`
  setting `hotkey.ignoreDefaultPrevented: true`. Keys already consumed via
  `event.preventDefault()` outside TanStack Hotkeys (such as Base UI popovers,
  menus, selects, custom controls, or CodeMirror) are not double-handled.
  Commands that must preempt descendants (`view.toggleBottomPanel`,
  `view.toggleTerminal`) opt into `capture: true` explicitly.
- **Unified command dispatcher (`editor/src/renderer/hotkeys/editor-hotkey-dispatcher.ts`):**
  Both renderer TanStack hotkey callbacks and Electron main's forwarded
  `IPC_CHANNELS.EDITOR_SHORTCUT` events call `dispatchEditorHotkey(id, event)`.
  A `WeakSet<KeyboardEvent>` prevents duplicate execution per event.
- **IME composition:** Both renderer and Electron main ignore events while
  `isComposing` is true.
- **Key repeat:** `edit.undo`, `edit.redo`, `window.zoomIn`, and
  `window.zoomOut` allow auto-repeat (`allowRepeat: true`). All other commands
  fire once per press until released.
- **Text inputs and CodeMirror:** `edit.undo` and `edit.redo` set
  `ignoreInputs: true` and skip editable text controls (`<input>` text types,
  `<textarea>`, `<select>`, `contenteditable`, `[role="textbox"]`,
  `[role="searchbox"]`, `.cm-editor`) so native and CodeMirror document history
  stays intact, while non-text inputs (`checkbox`, `radio`, `range`, `color`,
  `button`) still invoke Project Undo/Redo.
- **Hotspot Focus precedence:** When the active workbench tab owns an active
  Hotspot Focus session (`useHotspotFocusStore`), `edit.undo` and `edit.redo`
  route to that session's history first and fall back to Project command history
  otherwise. Local canvas keys (`Enter`, `Escape`, `Delete`/`Backspace`) remain
  local to `HotspotImageStage`.
- **Embedded Terminal isolation:** Targets inside `[data-terminal-panel]` are
  ignored by renderer hotkeys unless `terminalAllowed` is true
  (`view.toggleTerminal`, `view.toggleBottomPanel`, and `window.*`). All other
  keys and xterm clipboard/PTY bindings pass through to xterm and the shell.
- **Modal dialogs and sheets:** `DialogContent` and `SheetContent` wrap their
  rendered content in `ModalHotkeyScope` (`<HotkeysProvider scope={id} exclusive>`).
  `dispatchEditorHotkey` queries `getHotkeyManager().scopes.state.exclusive` so
  open modal dialogs and sheets suspend background shortcuts without blocking
  non-modal Base UI popovers (which also carry `role="dialog"`) or Base UI's
  `Escape`/`Tab`/arrow navigation.
- **Sidebar primitive:** `AppShell` passes `disableKeyboardShortcut` to
  `SidebarProvider` so `view.toggleSidebar` is owned solely by the central
  registry.
- **Persistent mounted editors (`keep-mounted-while-open`):** Inactive or
  background-group editor panes (`inert`, `data-hidden="true"`,
  `aria-hidden="true"`, or non-active `data-workbench-group-id`) are skipped by
  `dispatchEditorHotkey`, and viewport edit overlays gate shortcut handling on
  active/visible group ownership rather than mount state.

## Electron Main Adapter and Recording Lock

Electron main (`editor/src/main.ts`, `installWindowShortcuts`) keeps a thin
`webContents.on('before-input-event', ...)` adapter solely for:

1. Executing `window.*` commands (`toggleFullscreen`, `toggleDevTools`,
   `zoomIn`, `zoomOut`, `resetZoom`).
2. Intercepting applicable shortcuts when focus is inside a classified child
   preview iframe (which Chromium isolates from the top-level renderer DOM) and
   forwarding the semantic `EditorHotkeyId` over `IPC_CHANNELS.EDITOR_SHORTCUT`.

Matching in main runs through `resolveElectronMainHotkeyAction` in
`editor/src/shared/editor-hotkeys.ts`, which uses framework-agnostic
`@tanstack/hotkeys` (`matchesKeyboardEvent`) so React is never imported into
main or preload. `Menu.setApplicationMenu(null)` remains enforced on all
platforms.

Two narrow guarded IPC channels (`editor/src/shared/ipc-channels.ts`,
`editor/src/main/editor-ipc-trust-boundary.ts`) synchronize main with renderer:

- `IPC_CHANNELS.HOTKEYS_SYNC_OVERRIDES` (`noveltea:hotkeys-sync-overrides`):
  Validates the sparse `EditorHotkeyOverrides` map with Zod and updates main's
  effective bindings on preference hydration and change.
- `IPC_CHANNELS.HOTKEYS_SET_RECORDING` (`noveltea:hotkeys-set-recording`):
  Validates a boolean recording lock. While `true`, main skips all window and
  child-frame shortcut interception (after the `interactive` frame check) so
  recording `F11`, Zoom, DevTools, or global chords never triggers side effects.
  Main also clears the lock defensively on window `blur` and `closed`, and the
  recorder releases it on commit, cancel, blur, visibility hide, or unmount.

## Three-Mode Preview Frame Routing and Viewport Edit Parity

Preview iframes are classified by `classifyPreviewShortcutFrame`
(`editor/src/shared/editor-hotkeys.ts` via `enginePreviewServer.shortcutFrameMode`)
using the focused frame's authenticated origin, `/` path, `sessionToken`, and
`previewShortcuts` query parameter (updated dynamically over the preview
MessageChannel via `set-preview-shortcut-mode`):

| Frame Mode | Used By | Main Interception Behavior |
| --- | --- | --- |
| `'edit'` | Stage Edit, Composition Edit, Room Edit | Intercepts bound `window.*` and modifier/function-key renderer shortcuts (`global`/`workbench`) and forwards semantic IDs. Unmodified keys pass through to the viewport input owner so RMB+`WASD/QE` Fly and `Space` pan always evaluate before tool shortcuts. |
| `'interactive'` | Play (`runtime`), Layout, Dialogue, Scene, Stage/Composition/Room Preview mode, Settings built-in viewport demo | Returns immediately without intercepting any key; runtime **Input Actions**, `StageController`s, and RmlUi controls retain 100% keyboard ownership. |
| `'passive-preview'` | Visual-only derived previews (Character, Material, Typography, Model Asset Inspector) | Intercepts bound `window.*`, `global`, and `workbench` modifier chords (`Ctrl`/`Meta`/`Alt`). Never intercepts unmodified keys or `viewport.*` commands. |
| `'unrelated'` | Unauthenticated origins, missing/mismatched `sessionToken`, or other child frames | Never intercepts child-frame shortcuts. |

For Viewport Edit shortcuts (`viewport.*`), the renderer serializes the active
effective bindings into pre-parsed `StageViewportShortcutBinding` descriptors
inside `StageViewportEditConfig.viewportShortcuts` (validated strictly in
`editor/src/shared/preview-protocol.ts`). Both the live host-DOM overlay
(`<StageViewportInputSurface>`, `hostInput: true`) and the embedded preview
widget fallback (`web/widget.html`, `!hostInput`) match against those same
descriptors rather than hardcoded key maps, while preserving RMB+`WASD/QE` Fly
and `Space` pan precedence.

## Settings -> Keyboard Shortcuts and Live Derived Labels

- **Settings UI (`editor/src/renderer/components/KeyboardShortcutsSettings.tsx`):**
  Mounted as the `shortcuts` category inside Editor Settings' shared
  `CategorizedEditorLayout` (deep-link target `settings.shortcuts`, also
  reachable from the Command Palette). Supports category grouping, search (by
  localized label, description, category, command ID, or formatted binding),
  interactive single-chord recording via `useHotkeyRecorder` with live held
  modifier feedback, unbind (`Backspace`/`Delete` or row button), per-command
  Reset, and section-level **Reset all shortcuts** confirmation. Rows stay
  single-line and fixed-height (including while recording): command
  descriptions and the Fly-key note are tooltips, scope is implied by the
  category heading rather than per-row badges, and unbind/reset actions appear
  only on row hover or keyboard focus. Shifted symbols follow TanStack's
  recorder contract: Ctrl+Shift+`[` on a US layout records `Mod+{` because the
  symbol already implies Shift, and matching accepts the implicit Shift.
- **Validation and scope-aware conflicts:**
  `validateEditorHotkeyBinding` rejects bare modifiers, whitespace, invalid
  chords, non-rebindable `viewport.cancel`, and unmodified non-function keys in
  `global`/`workbench`/`window` scopes. In `viewport-edit`, single keys and
  modifier chords are permitted while `Space` and `Escape` are reserved, and
  unmodified `W`/`A`/`S`/`D`/`Q`/`E` bindings surface a non-blocking Fly-key
  note. `findEditorHotkeyConflicts` checks overlapping scopes (`global` and
  `window` overlap all scopes; `workbench` and `viewport-edit` overlap each
  other) and presents an inline prompt offering **Assign & Unbind Conflicting**
  or **Cancel**.
- **Viewport Settings handoff (`editor/src/renderer/components/WorldViewportSettings.tsx`):**
  Displays the live formatted binding for `viewport.toggleCameraPreview` (or a
  localized Unbound label) with a button that navigates directly to
  `settings.shortcuts`.
- **Live derived labels (`editor/src/renderer/hotkeys/use-command-hotkey-label.ts`):**
  `useCommandHotkeyLabel`, `useCommandHotkeyLabels`, and
  `useOsClipboardHotkeyLabel` (backed by `useFormatForDisplay`) drive live
  platform-native labels (`⌘⇧P` on macOS, `Ctrl+Shift+P` on Windows/Linux, and
  omitted when unbound) across:
  1. Application Menu Bar (including platform-formatted OS Cut/Copy/Paste),
  2. Command Palette / Search Selector rows (`hotkeyId` metadata),
  3. Viewport Edit toolbars, tooltips, and shortcut help (`StageViewportToolbar`
     and `BuiltinViewportPreview`),
  4. Viewport Settings (`WorldViewportSettings`), and
  5. Interpolated localized save hints (`candidateRepair.saveHint` /
     `candidateRepair.saveHintUnbound`).
