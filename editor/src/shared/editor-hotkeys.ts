import {
  areHotkeysEqual,
  defineAppHotkeys,
  findAppHotkeyConflicts,
  hasNonModifierKey,
  matchesKeyboardEvent,
  parseHotkey,
  resolveHotkeys,
  validateHotkey,
  type AppHotkeyBinding,
  type CustomHotkeys,
  type HotkeyChord,
  type HotkeyPlatform,
  type RecordedKeyPresses,
} from '@tanstack/hotkeys';
import { z } from 'zod';

export type EditorHotkeyCategory = 'file' | 'edit' | 'view' | 'window' | 'viewport';
export type EditorHotkeyScope = 'global' | 'workbench' | 'window' | 'viewport-edit';
export type EditorHotkeyOwner = 'renderer' | 'main';
export type PreviewShortcutFrameMode = 'unrelated' | 'interactive' | 'edit' | 'passive-preview';

export interface EditorHotkeyMetadata {
  readonly category: EditorHotkeyCategory;
  readonly scope: EditorHotkeyScope;
  readonly owner: EditorHotkeyOwner;
  readonly allowRepeat: boolean;
  readonly ignoreInputs: boolean;
  readonly terminalAllowed: boolean;
  readonly rebindable: boolean;
  readonly labelKey: string;
  readonly descriptionKey: string;
  readonly categoryLabelKey: string;
}

export const EDITOR_HOTKEY_CATEGORY_ORDER: readonly EditorHotkeyCategory[] = [
  'file',
  'edit',
  'view',
  'window',
  'viewport',
] as const;

export const EDITOR_HOTKEY_CATEGORY_LABEL_KEYS: Readonly<Record<EditorHotkeyCategory, string>> = {
  file: 'shortcuts.categories.file',
  edit: 'shortcuts.categories.edit',
  view: 'shortcuts.categories.view',
  window: 'shortcuts.categories.window',
  viewport: 'shortcuts.categories.viewport',
};

export const EDITOR_HOTKEYS = defineAppHotkeys({
  'file.new': {
    hotkey: 'Mod+N',
    scope: 'global',
    meta: { name: 'shortcuts.commands.file.new.label', group: 'file' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'file.open': {
    hotkey: 'Mod+O',
    scope: 'global',
    meta: { name: 'shortcuts.commands.file.open.label', group: 'file' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'file.save': {
    hotkey: 'Mod+S',
    scope: 'global',
    meta: { name: 'shortcuts.commands.file.save.label', group: 'file' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'file.saveAll': {
    hotkey: null,
    scope: 'global',
    meta: { name: 'shortcuts.commands.file.saveAll.label', group: 'file' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'file.saveAs': {
    hotkey: 'Mod+Shift+S',
    scope: 'global',
    meta: { name: 'shortcuts.commands.file.saveAs.label', group: 'file' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'edit.undo': {
    hotkey: 'Mod+Z',
    scope: 'workbench',
    meta: { name: 'shortcuts.commands.edit.undo.label', group: 'edit' },
    options: { requireReset: false, ignoreInputs: true },
  },
  'edit.redo': {
    hotkey: {
      default: 'Mod+Shift+Z',
      alternates: ['Mod+Y', 'Control+Y'],
    },
    scope: 'workbench',
    meta: { name: 'shortcuts.commands.edit.redo.label', group: 'edit' },
    options: { requireReset: false, ignoreInputs: true },
  },
  'workbench.closeActiveTab': {
    hotkey: 'Mod+W',
    scope: 'workbench',
    meta: { name: 'shortcuts.commands.workbench.closeActiveTab.label', group: 'view' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'workbench.reopenClosedTab': {
    hotkey: 'Mod+Shift+T',
    scope: 'workbench',
    meta: { name: 'shortcuts.commands.workbench.reopenClosedTab.label', group: 'view' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'view.commandPalette': {
    hotkey: {
      default: 'Mod+Shift+P',
      alternates: ['Mod+P'],
    },
    scope: 'global',
    meta: { name: 'shortcuts.commands.view.commandPalette.label', group: 'view' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'view.toggleBottomPanel': {
    hotkey: 'Mod+J',
    scope: 'global',
    meta: { name: 'shortcuts.commands.view.toggleBottomPanel.label', group: 'view' },
    options: { requireReset: true, ignoreInputs: false, capture: true },
  },
  'view.toggleTerminal': {
    hotkey: 'Mod+`',
    scope: 'global',
    meta: { name: 'shortcuts.commands.view.toggleTerminal.label', group: 'view' },
    options: { requireReset: true, ignoreInputs: false, capture: true },
  },
  'view.toggleSidebar': {
    hotkey: 'Mod+B',
    scope: 'global',
    meta: { name: 'shortcuts.commands.view.toggleSidebar.label', group: 'view' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'view.togglePreview': {
    hotkey: null,
    scope: 'workbench',
    meta: { name: 'shortcuts.commands.view.togglePreview.label', group: 'view' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'window.toggleFullscreen': {
    hotkey: 'F11',
    scope: 'window',
    meta: { name: 'shortcuts.commands.window.toggleFullscreen.label', group: 'window' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'window.toggleDevTools': {
    hotkey: 'Mod+Shift+I',
    scope: 'window',
    meta: { name: 'shortcuts.commands.window.toggleDevTools.label', group: 'window' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'window.zoomIn': {
    hotkey: {
      default: 'Mod+=',
      alternates: ['Mod++', 'Mod+[NumpadAdd]'],
    },
    scope: 'window',
    meta: { name: 'shortcuts.commands.window.zoomIn.label', group: 'window' },
    options: { requireReset: false, ignoreInputs: false },
  },
  'window.zoomOut': {
    hotkey: {
      default: 'Mod+-',
      alternates: ['Mod+[NumpadSubtract]'],
    },
    scope: 'window',
    meta: { name: 'shortcuts.commands.window.zoomOut.label', group: 'window' },
    options: { requireReset: false, ignoreInputs: false },
  },
  'window.resetZoom': {
    hotkey: {
      default: 'Mod+0',
      alternates: ['Mod+[Numpad0]'],
    },
    scope: 'window',
    meta: { name: 'shortcuts.commands.window.resetZoom.label', group: 'window' },
    options: { requireReset: true, ignoreInputs: false },
  },
  'viewport.select': {
    hotkey: 'Q',
    scope: 'viewport-edit',
    meta: { name: 'shortcuts.commands.viewport.select.label', group: 'viewport' },
    options: { requireReset: true, ignoreInputs: true },
  },
  'viewport.move': {
    hotkey: 'W',
    scope: 'viewport-edit',
    meta: { name: 'shortcuts.commands.viewport.move.label', group: 'viewport' },
    options: { requireReset: true, ignoreInputs: true },
  },
  'viewport.rotate': {
    hotkey: 'E',
    scope: 'viewport-edit',
    meta: { name: 'shortcuts.commands.viewport.rotate.label', group: 'viewport' },
    options: { requireReset: true, ignoreInputs: true },
  },
  'viewport.scale': {
    hotkey: 'R',
    scope: 'viewport-edit',
    meta: { name: 'shortcuts.commands.viewport.scale.label', group: 'viewport' },
    options: { requireReset: true, ignoreInputs: true },
  },
  'viewport.orientation': {
    hotkey: 'T',
    scope: 'viewport-edit',
    meta: { name: 'shortcuts.commands.viewport.orientation.label', group: 'viewport' },
    options: { requireReset: true, ignoreInputs: true },
  },
  'viewport.pivot': {
    hotkey: 'V',
    scope: 'viewport-edit',
    meta: { name: 'shortcuts.commands.viewport.pivot.label', group: 'viewport' },
    options: { requireReset: true, ignoreInputs: true },
  },
  'viewport.frame': {
    hotkey: 'F',
    scope: 'viewport-edit',
    meta: { name: 'shortcuts.commands.viewport.frame.label', group: 'viewport' },
    options: { requireReset: true, ignoreInputs: true },
  },
  'viewport.cancel': {
    hotkey: 'Escape',
    scope: 'viewport-edit',
    meta: { name: 'shortcuts.commands.viewport.cancel.label', group: 'viewport' },
    options: { requireReset: true, ignoreInputs: true },
  },
  'viewport.toggleCameraPreview': {
    hotkey: 'P',
    scope: 'viewport-edit',
    meta: { name: 'shortcuts.commands.viewport.toggleCameraPreview.label', group: 'viewport' },
    options: { requireReset: true, ignoreInputs: true },
  },
});

declare module '@tanstack/hotkeys' {
  interface Register {
    appHotkeys: typeof EDITOR_HOTKEYS;
  }
}

export type EditorHotkeyId = keyof typeof EDITOR_HOTKEYS;
export type WindowHotkeyId = Extract<EditorHotkeyId, `window.${string}`>;
export type ViewportHotkeyId = Extract<EditorHotkeyId, `viewport.${string}`>;
export type EditorHotkeyOverrides = Partial<Record<EditorHotkeyId, HotkeyChord | null>>;

function metadataEntry(
  id: EditorHotkeyId,
  category: EditorHotkeyCategory,
  scope: EditorHotkeyScope,
  options: {
    owner?: EditorHotkeyOwner;
    allowRepeat?: boolean;
    ignoreInputs?: boolean;
    terminalAllowed?: boolean;
    rebindable?: boolean;
  } = {},
): EditorHotkeyMetadata {
  return {
    category,
    scope,
    owner: options.owner ?? 'renderer',
    allowRepeat: options.allowRepeat ?? false,
    ignoreInputs: options.ignoreInputs ?? false,
    terminalAllowed: options.terminalAllowed ?? false,
    rebindable: options.rebindable ?? true,
    labelKey: `shortcuts.commands.${id}.label`,
    descriptionKey: `shortcuts.commands.${id}.description`,
    categoryLabelKey: EDITOR_HOTKEY_CATEGORY_LABEL_KEYS[category],
  };
}

export const EDITOR_HOTKEY_METADATA: Readonly<Record<EditorHotkeyId, EditorHotkeyMetadata>> = {
  'file.new': metadataEntry('file.new', 'file', 'global'),
  'file.open': metadataEntry('file.open', 'file', 'global'),
  'file.save': metadataEntry('file.save', 'file', 'global'),
  'file.saveAll': metadataEntry('file.saveAll', 'file', 'global'),
  'file.saveAs': metadataEntry('file.saveAs', 'file', 'global'),
  'edit.undo': metadataEntry('edit.undo', 'edit', 'workbench', {
    allowRepeat: true,
    ignoreInputs: true,
  }),
  'edit.redo': metadataEntry('edit.redo', 'edit', 'workbench', {
    allowRepeat: true,
    ignoreInputs: true,
  }),
  'workbench.closeActiveTab': metadataEntry('workbench.closeActiveTab', 'view', 'workbench'),
  'workbench.reopenClosedTab': metadataEntry('workbench.reopenClosedTab', 'view', 'workbench'),
  'view.commandPalette': metadataEntry('view.commandPalette', 'view', 'global'),
  'view.toggleBottomPanel': metadataEntry('view.toggleBottomPanel', 'view', 'global', {
    terminalAllowed: true,
  }),
  'view.toggleTerminal': metadataEntry('view.toggleTerminal', 'view', 'global', {
    terminalAllowed: true,
  }),
  'view.toggleSidebar': metadataEntry('view.toggleSidebar', 'view', 'global'),
  'view.togglePreview': metadataEntry('view.togglePreview', 'view', 'workbench'),
  'window.toggleFullscreen': metadataEntry('window.toggleFullscreen', 'window', 'window', {
    owner: 'main',
    terminalAllowed: true,
  }),
  'window.toggleDevTools': metadataEntry('window.toggleDevTools', 'window', 'window', {
    owner: 'main',
    terminalAllowed: true,
  }),
  'window.zoomIn': metadataEntry('window.zoomIn', 'window', 'window', {
    owner: 'main',
    allowRepeat: true,
    terminalAllowed: true,
  }),
  'window.zoomOut': metadataEntry('window.zoomOut', 'window', 'window', {
    owner: 'main',
    allowRepeat: true,
    terminalAllowed: true,
  }),
  'window.resetZoom': metadataEntry('window.resetZoom', 'window', 'window', {
    owner: 'main',
    terminalAllowed: true,
  }),
  'viewport.select': metadataEntry('viewport.select', 'viewport', 'viewport-edit', {
    ignoreInputs: true,
  }),
  'viewport.move': metadataEntry('viewport.move', 'viewport', 'viewport-edit', {
    ignoreInputs: true,
  }),
  'viewport.rotate': metadataEntry('viewport.rotate', 'viewport', 'viewport-edit', {
    ignoreInputs: true,
  }),
  'viewport.scale': metadataEntry('viewport.scale', 'viewport', 'viewport-edit', {
    ignoreInputs: true,
  }),
  'viewport.orientation': metadataEntry('viewport.orientation', 'viewport', 'viewport-edit', {
    ignoreInputs: true,
  }),
  'viewport.pivot': metadataEntry('viewport.pivot', 'viewport', 'viewport-edit', {
    ignoreInputs: true,
  }),
  'viewport.frame': metadataEntry('viewport.frame', 'viewport', 'viewport-edit', {
    ignoreInputs: true,
  }),
  'viewport.cancel': metadataEntry('viewport.cancel', 'viewport', 'viewport-edit', {
    ignoreInputs: true,
    rebindable: false,
  }),
  'viewport.toggleCameraPreview': metadataEntry(
    'viewport.toggleCameraPreview',
    'viewport',
    'viewport-edit',
    { ignoreInputs: true },
  ),
};

export const EDITOR_HOTKEY_IDS = Object.keys(EDITOR_HOTKEYS) as readonly EditorHotkeyId[];

export const WINDOW_HOTKEY_IDS = EDITOR_HOTKEY_IDS.filter(
  (id): id is WindowHotkeyId => EDITOR_HOTKEY_METADATA[id].owner === 'main',
);

export const VIEWPORT_HOTKEY_IDS = EDITOR_HOTKEY_IDS.filter(
  (id): id is ViewportHotkeyId => EDITOR_HOTKEY_METADATA[id].scope === 'viewport-edit',
);

export function isEditorHotkeyId(value: string): value is EditorHotkeyId {
  return Object.hasOwn(EDITOR_HOTKEYS, value);
}

export function electronPlatformToHotkeyPlatform(platform: string): HotkeyPlatform {
  if (platform === 'darwin') return 'mac';
  if (platform === 'win32') return 'windows';
  return 'linux';
}

export function editorHotkeyScopesOverlap(a: EditorHotkeyScope, b: EditorHotkeyScope): boolean {
  if (a === b) return true;
  if (a === 'global' || b === 'global' || a === 'window' || b === 'window') return true;
  if (
    (a === 'workbench' && b === 'viewport-edit') ||
    (a === 'viewport-edit' && b === 'workbench')
  ) {
    return true;
  }
  return false;
}

const FUNCTION_KEY_PATTERN = /^F(?:[1-9]|1\d|2[0-4])$/u;
const VIEWPORT_FLY_KEYS = new Set(['W', 'A', 'S', 'D', 'Q', 'E']);
const VIEWPORT_FLY_CODES = new Set(['KeyW', 'KeyA', 'KeyS', 'KeyD', 'KeyQ', 'KeyE']);

export type EditorHotkeyValidationError =
  | 'not-rebindable'
  | 'invalid-chord'
  | 'modifier-only'
  | 'modifier-or-function-key-required'
  | 'viewport-reserved-key';

export type EditorHotkeyValidationNote = 'viewport-fly-overlap';

export interface EditorHotkeyValidationResult {
  readonly valid: boolean;
  readonly error?: EditorHotkeyValidationError;
  readonly notes: readonly EditorHotkeyValidationNote[];
}

export function validateEditorHotkeyBinding(
  id: EditorHotkeyId,
  binding: string | null,
  platform: HotkeyPlatform = 'linux',
): EditorHotkeyValidationResult {
  const metadata = EDITOR_HOTKEY_METADATA[id];
  if (!metadata.rebindable) {
    return { valid: false, error: 'not-rebindable', notes: [] };
  }
  if (binding === null) {
    return { valid: true, notes: [] };
  }
  if (typeof binding !== 'string' || binding.length === 0 || /\s/u.test(binding)) {
    return { valid: false, error: 'invalid-chord', notes: [] };
  }

  const check = validateHotkey(binding);
  if (!check.valid || check.errors.length > 0 || check.warnings.length > 0) {
    const isModifierOnly = check.errors.some((issue) => issue.reason === 'modifier-only');
    return {
      valid: false,
      error: isModifierOnly ? 'modifier-only' : 'invalid-chord',
      notes: [],
    };
  }

  const parsed = parseHotkey(binding, platform);
  if (!hasNonModifierKey(parsed, platform)) {
    return { valid: false, error: 'modifier-only', notes: [] };
  }

  const keyName = parsed.key;
  const codeName = parsed.code;
  const hasPrimaryModifier = parsed.ctrl || parsed.alt || parsed.meta;
  const isFunctionKey =
    (typeof keyName === 'string' && FUNCTION_KEY_PATTERN.test(keyName)) ||
    (typeof codeName === 'string' && FUNCTION_KEY_PATTERN.test(codeName));

  if (metadata.scope === 'viewport-edit') {
    if (
      keyName === 'Space' ||
      codeName === 'Space' ||
      keyName === 'Escape' ||
      codeName === 'Escape'
    ) {
      return { valid: false, error: 'viewport-reserved-key', notes: [] };
    }
    const notes: EditorHotkeyValidationNote[] = [];
    if (
      !hasPrimaryModifier &&
      !parsed.shift &&
      ((typeof keyName === 'string' && VIEWPORT_FLY_KEYS.has(keyName.toUpperCase())) ||
        (typeof codeName === 'string' && VIEWPORT_FLY_CODES.has(codeName)))
    ) {
      notes.push('viewport-fly-overlap');
    }
    return { valid: true, notes };
  }

  if (!hasPrimaryModifier && !isFunctionKey) {
    return { valid: false, error: 'modifier-or-function-key-required', notes: [] };
  }

  return { valid: true, notes: [] };
}

export function resolveEffectiveEditorHotkeys(
  id: EditorHotkeyId,
  overrides: EditorHotkeyOverrides | undefined,
  platform: HotkeyPlatform,
): HotkeyChord[] {
  if (overrides && Object.hasOwn(overrides, id)) {
    const override = overrides[id];
    if (override === null) return [];
    if (typeof override === 'string') return [override];
  }
  const binding: AppHotkeyBinding = EDITOR_HOTKEYS[id].defaultHotkey;
  const resolved = resolveHotkeys(binding, platform);
  return resolved.filter((entry): entry is HotkeyChord => typeof entry === 'string');
}

export function resolvePrimaryEditorHotkey(
  id: EditorHotkeyId,
  overrides: EditorHotkeyOverrides | undefined,
  platform: HotkeyPlatform,
): HotkeyChord | null {
  return resolveEffectiveEditorHotkeys(id, overrides, platform)[0] ?? null;
}

export function findEditorHotkeyConflicts(
  targetId: EditorHotkeyId,
  candidateChord: HotkeyChord,
  overrides: EditorHotkeyOverrides | undefined,
  platform: HotkeyPlatform,
  recordedWith?: RecordedKeyPresses,
): EditorHotkeyId[] {
  const targetScope = EDITOR_HOTKEY_METADATA[targetId].scope;
  const conflicts: EditorHotkeyId[] = [];
  for (const otherId of EDITOR_HOTKEY_IDS) {
    if (otherId === targetId) continue;
    if (!editorHotkeyScopesOverlap(targetScope, EDITOR_HOTKEY_METADATA[otherId].scope)) continue;
    const otherChords = resolveEffectiveEditorHotkeys(otherId, overrides, platform);
    const collides = otherChords.some((otherChord) => {
      if (areHotkeysEqual(candidateChord, otherChord, platform)) return true;
      if (recordedWith?.event && matchesKeyboardEvent(recordedWith.event, otherChord, platform)) {
        return true;
      }
      return false;
    });
    if (collides) conflicts.push(otherId);
  }
  return conflicts;
}

export function findDefaultEditorHotkeyConflicts(
  platforms: readonly HotkeyPlatform[] = ['mac', 'windows', 'linux'],
) {
  return findAppHotkeyConflicts(EDITOR_HOTKEYS, { platforms: [...platforms] });
}

export function normalizeEditorHotkeyOverrides(value: unknown): EditorHotkeyOverrides {
  if (!value || typeof value !== 'object' || Array.isArray(value)) return {};
  const result: EditorHotkeyOverrides = {};
  for (const [rawId, rawBinding] of Object.entries(value as Record<string, unknown>)) {
    if (!isEditorHotkeyId(rawId)) continue;
    if (rawBinding !== null && typeof rawBinding !== 'string') continue;
    if (!validateEditorHotkeyBinding(rawId, rawBinding).valid) continue;
    result[rawId] = rawBinding as HotkeyChord | null;
  }
  return result;
}

export const editorHotkeyOverridesSchema: z.ZodType<EditorHotkeyOverrides> = z
  .record(z.string(), z.union([z.string(), z.null()]))
  .superRefine((record, context) => {
    for (const [rawId, rawBinding] of Object.entries(record)) {
      if (!isEditorHotkeyId(rawId)) {
        context.addIssue({
          code: 'custom',
          path: [rawId],
          message: `Unknown editor hotkey command "${rawId}".`,
        });
        continue;
      }
      const validation = validateEditorHotkeyBinding(rawId, rawBinding);
      if (!validation.valid) {
        context.addIssue({
          code: 'custom',
          path: [rawId],
          message: `Invalid binding for "${rawId}": ${validation.error ?? 'invalid-chord'}.`,
        });
      }
    }
  })
  .transform((record) => record as EditorHotkeyOverrides);

export function toTanStackCustomHotkeys(
  overrides: EditorHotkeyOverrides,
): CustomHotkeys<typeof EDITOR_HOTKEYS> {
  return overrides as CustomHotkeys<typeof EDITOR_HOTKEYS>;
}

export interface EditorBeforeInputEvent {
  type: string;
  key: string;
  code?: string;
  control: boolean;
  meta: boolean;
  alt: boolean;
  shift: boolean;
  isAutoRepeat?: boolean;
  isComposing?: boolean;
}

function beforeInputToKeyboardEvent(input: EditorBeforeInputEvent): KeyboardEvent {
  return {
    key: input.key,
    code: input.code ?? '',
    ctrlKey: input.control,
    metaKey: input.meta,
    altKey: input.alt,
    shiftKey: input.shift,
    repeat: Boolean(input.isAutoRepeat),
    isComposing: Boolean(input.isComposing),
    location: 0,
    keyCode: 0,
    getModifierState: () => false,
  } as unknown as KeyboardEvent;
}

export function matchesEditorHotkeyEvent(
  event: KeyboardEvent,
  id: EditorHotkeyId,
  overrides: EditorHotkeyOverrides | undefined,
  platform: HotkeyPlatform,
): boolean {
  const chords = resolveEffectiveEditorHotkeys(id, overrides, platform);
  return chords.some((chord) => matchesKeyboardEvent(event, chord, platform));
}

export function matchEditorHotkeyInput(
  input: EditorBeforeInputEvent,
  candidateIds: readonly EditorHotkeyId[],
  overrides: EditorHotkeyOverrides | undefined,
  platform: HotkeyPlatform,
): EditorHotkeyId | null {
  if (input.type !== 'keyDown' || input.isComposing) return null;
  const synthetic = beforeInputToKeyboardEvent(input);
  for (const id of candidateIds) {
    if (matchesEditorHotkeyEvent(synthetic, id, overrides, platform)) {
      return id;
    }
  }
  return null;
}

export type ElectronMainHotkeyAction =
  | {
      readonly kind: 'window';
      readonly id: WindowHotkeyId;
      readonly execute: boolean;
    }
  | {
      readonly kind: 'forward';
      readonly id: EditorHotkeyId;
      readonly execute: boolean;
    };

const CHILD_FRAME_EDIT_IDS = EDITOR_HOTKEY_IDS.filter(
  (id) => EDITOR_HOTKEY_METADATA[id].owner === 'renderer',
);

const CHILD_FRAME_PASSIVE_PREVIEW_IDS = EDITOR_HOTKEY_IDS.filter((id) => {
  const meta = EDITOR_HOTKEY_METADATA[id];
  return meta.owner === 'renderer' && (meta.scope === 'global' || meta.scope === 'workbench');
});

/**
 * Evaluates Electron's `before-input-event` through `@tanstack/hotkeys` core
 * matching using the synced user overrides and recording lock.
 */
export function resolveElectronMainHotkeyAction(options: {
  input: EditorBeforeInputEvent;
  childFrame: boolean;
  frameMode: PreviewShortcutFrameMode;
  overrides: EditorHotkeyOverrides;
  recording: boolean;
  platform: HotkeyPlatform;
}): ElectronMainHotkeyAction | null {
  const { input, childFrame, frameMode, overrides, recording, platform } = options;
  if (input.type !== 'keyDown' || input.isComposing) return null;

  // Interactive previews (Play, Layout, Dialogue, Scene, Preview mode, Settings demo)
  // own 100% of keyboard input while focused.
  if (childFrame && frameMode === 'interactive') return null;

  // Recording lock pauses all main-side shortcut interception immediately so
  // users can rebind F11, Zoom, DevTools, and global chords without side effects.
  if (recording) return null;

  const isRepeat = Boolean(input.isAutoRepeat);

  const windowId = matchEditorHotkeyInput(input, WINDOW_HOTKEY_IDS, overrides, platform);
  if (windowId) {
    return {
      kind: 'window',
      id: windowId as WindowHotkeyId,
      execute: !isRepeat || EDITOR_HOTKEY_METADATA[windowId].allowRepeat,
    };
  }

  // Normal main-frame focus keeps DOM-aware TanStack Hotkeys handling in renderer.
  if (!childFrame || frameMode === 'unrelated') return null;

  const hasPrimaryModifier = input.control || input.meta || input.alt;
  const isFunctionKey =
    FUNCTION_KEY_PATTERN.test(input.key) ||
    (typeof input.code === 'string' && FUNCTION_KEY_PATTERN.test(input.code));

  if (frameMode === 'edit') {
    // Unmodified keys in an Edit iframe must reach the viewport input owner so
    // RMB+WASD/QE Fly and Space pan always evaluate before tool shortcuts.
    if (!hasPrimaryModifier && !isFunctionKey) return null;
    const matched = matchEditorHotkeyInput(input, CHILD_FRAME_EDIT_IDS, overrides, platform);
    if (!matched) return null;
    return {
      kind: 'forward',
      id: matched,
      execute: !isRepeat || EDITOR_HOTKEY_METADATA[matched].allowRepeat,
    };
  }

  if (frameMode === 'passive-preview') {
    // Passive visual previews allow global/workbench modifier shortcuts only.
    if (!hasPrimaryModifier && !isFunctionKey) return null;
    const matched = matchEditorHotkeyInput(
      input,
      CHILD_FRAME_PASSIVE_PREVIEW_IDS,
      overrides,
      platform,
    );
    if (!matched) return null;
    return {
      kind: 'forward',
      id: matched,
      execute: !isRepeat || EDITOR_HOTKEY_METADATA[matched].allowRepeat,
    };
  }

  return null;
}

/** The main process must classify the actual focused frame before consuming
 * keyboard input. Never infer Edit or Passive Preview from the selected tab. */
export function classifyPreviewShortcutFrame(
  frameUrl: string,
  session: { origin: string; sessionToken: string } | null,
): PreviewShortcutFrameMode {
  if (!session) return 'unrelated';
  try {
    const url = new URL(frameUrl);
    if (
      url.origin !== session.origin ||
      url.pathname !== '/' ||
      url.searchParams.get('sessionToken') !== session.sessionToken
    ) {
      return 'unrelated';
    }
    const explicitMode = url.searchParams.get('previewShortcuts');
    if (explicitMode === 'edit' || url.searchParams.get('stageViewport') === 'edit') {
      return 'edit';
    }
    if (explicitMode === 'passive-preview') {
      return 'passive-preview';
    }
    return 'interactive';
  } catch {
    return 'unrelated';
  }
}
