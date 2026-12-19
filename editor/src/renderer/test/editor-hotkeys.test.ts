import { describe, expect, it } from 'vite-plus/test';
import {
  EDITOR_HOTKEYS,
  EDITOR_HOTKEY_IDS,
  EDITOR_HOTKEY_METADATA,
  MAX_HOTKEY_CHORD_LENGTH,
  classifyPreviewShortcutFrame,
  editorHotkeyOverridesSchema,
  editorHotkeyScopesOverlap,
  electronPlatformToHotkeyPlatform,
  findAllEditorHotkeyConflicts,
  findDefaultEditorHotkeyConflicts,
  findEditorHotkeyConflicts,
  normalizeEditorHotkeyOverrides,
  resolveEffectiveEditorHotkeys,
  resolveElectronMainHotkeyAction,
  validateEditorHotkeyBinding,
  type EditorBeforeInputEvent,
} from '../../shared/editor-hotkeys';

function input(overrides: Partial<EditorBeforeInputEvent>): EditorBeforeInputEvent {
  return {
    type: 'keyDown',
    key: '',
    code: '',
    control: false,
    meta: false,
    alt: false,
    shift: false,
    isAutoRepeat: false,
    isComposing: false,
    ...overrides,
  };
}

describe('editor-hotkeys declarative registry', () => {
  it('has zero scope-overlapping default conflicts across mac, windows, and linux', () => {
    expect(findDefaultEditorHotkeyConflicts(['mac', 'windows', 'linux'])).toEqual([]);
  });

  it('declares all required command families, built-in alternates, and unbound defaults', () => {
    expect(EDITOR_HOTKEY_IDS).toContain('file.saveAll');
    expect(EDITOR_HOTKEY_IDS).toContain('view.togglePreview');
    expect(EDITOR_HOTKEY_IDS).toContain('viewport.toggleCameraPreview');
    expect(EDITOR_HOTKEY_IDS).toContain('window.toggleFullscreen');

    expect(resolveEffectiveEditorHotkeys('file.saveAll', undefined, 'linux')).toEqual([]);
    expect(resolveEffectiveEditorHotkeys('view.togglePreview', undefined, 'linux')).toEqual([]);
    expect(
      resolveEffectiveEditorHotkeys('viewport.toggleCameraPreview', undefined, 'linux'),
    ).toEqual(['P']);
    expect(resolveEffectiveEditorHotkeys('view.commandPalette', undefined, 'linux')).toEqual([
      'Mod+Shift+P',
      'Mod+P',
    ]);
    expect(resolveEffectiveEditorHotkeys('edit.redo', undefined, 'linux')).toEqual([
      'Mod+Shift+Z',
      'Mod+Y',
    ]);
    expect(resolveEffectiveEditorHotkeys('edit.redo', undefined, 'mac')).toEqual([
      'Mod+Shift+Z',
      'Mod+Y',
      'Control+Y',
    ]);
    expect(resolveEffectiveEditorHotkeys('window.zoomIn', undefined, 'windows')).toEqual([
      'Mod+=',
      'Mod++',
      'Mod+[NumpadAdd]',
    ]);
    expect(resolveEffectiveEditorHotkeys('window.zoomOut', undefined, 'windows')).toEqual([
      'Mod+-',
      'Mod+[NumpadSubtract]',
    ]);
    expect(resolveEffectiveEditorHotkeys('window.resetZoom', undefined, 'windows')).toEqual([
      'Mod+0',
      'Mod+[Numpad0]',
    ]);
    expect(EDITOR_HOTKEY_METADATA['viewport.cancel'].rebindable).toBe(false);
    expect(EDITOR_HOTKEYS['edit.undo'].options?.requireReset).toBe(false);
    expect(EDITOR_HOTKEYS['file.save'].options?.requireReset).toBe(true);
  });

  it('maps Electron process platforms to TanStack hotkey platforms', () => {
    expect(electronPlatformToHotkeyPlatform('darwin')).toBe('mac');
    expect(electronPlatformToHotkeyPlatform('win32')).toBe('windows');
    expect(electronPlatformToHotkeyPlatform('linux')).toBe('linux');
  });
});

describe('editor-hotkeys validation and conflict detection', () => {
  it('enforces scope-appropriate recording validation rules', () => {
    // Reject bare modifiers and invalid/whitespace chords.
    expect(validateEditorHotkeyBinding('file.save', 'Control')).toEqual({
      valid: false,
      error: 'modifier-only',
      notes: [],
    });
    expect(validateEditorHotkeyBinding('file.save', 'Mod+ S')).toEqual({
      valid: false,
      error: 'invalid-chord',
      notes: [],
    });
    expect(validateEditorHotkeyBinding('file.save', '')).toEqual({
      valid: false,
      error: 'invalid-chord',
      notes: [],
    });

    // Global, workbench, and window scopes require a primary modifier or F1-F24.
    expect(validateEditorHotkeyBinding('file.save', 'S')).toEqual({
      valid: false,
      error: 'modifier-or-function-key-required',
      notes: [],
    });
    expect(validateEditorHotkeyBinding('edit.undo', 'Shift+Z')).toEqual({
      valid: false,
      error: 'modifier-or-function-key-required',
      notes: [],
    });
    expect(validateEditorHotkeyBinding('window.toggleFullscreen', 'F12')).toEqual({
      valid: true,
      notes: [],
    });
    expect(validateEditorHotkeyBinding('file.saveAll', 'Mod+Alt+S')).toEqual({
      valid: true,
      notes: [],
    });
    expect(validateEditorHotkeyBinding('file.save', null)).toEqual({
      valid: true,
      notes: [],
    });

    // viewport-edit allows single keys and chords, rejects Space/Escape, and flags Fly keys.
    expect(validateEditorHotkeyBinding('viewport.toggleCameraPreview', 'C')).toEqual({
      valid: true,
      notes: [],
    });
    expect(validateEditorHotkeyBinding('viewport.toggleCameraPreview', 'Mod+Alt+P')).toEqual({
      valid: true,
      notes: [],
    });
    expect(validateEditorHotkeyBinding('viewport.move', 'Space')).toEqual({
      valid: false,
      error: 'viewport-reserved-key',
      notes: [],
    });
    expect(validateEditorHotkeyBinding('viewport.move', 'Escape')).toEqual({
      valid: false,
      error: 'viewport-reserved-key',
      notes: [],
    });
    expect(validateEditorHotkeyBinding('viewport.cancel', 'C')).toEqual({
      valid: false,
      error: 'not-rebindable',
      notes: [],
    });
    expect(validateEditorHotkeyBinding('viewport.toggleCameraPreview', 'W')).toEqual({
      valid: true,
      notes: ['viewport-fly-overlap'],
    });
  });

  it('detects scope-overlapping conflicts across defaults, alternates, and user overrides', () => {
    expect(editorHotkeyScopesOverlap('global', 'viewport-edit')).toBe(true);
    expect(editorHotkeyScopesOverlap('window', 'workbench')).toBe(true);
    expect(editorHotkeyScopesOverlap('workbench', 'viewport-edit')).toBe(true);

    // Pairwise registry conflict check catches non-global overlapping scopes (window vs workbench vs viewport-edit).
    expect(
      findAllEditorHotkeyConflicts(
        { 'window.toggleFullscreen': 'Mod+Z', 'viewport.toggleCameraPreview': 'Mod+Z' },
        ['linux'],
      ).map((conflict) => conflict.ids),
    ).toEqual([
      ['edit.undo', 'window.toggleFullscreen'],
      ['edit.undo', 'viewport.toggleCameraPreview'],
      ['window.toggleFullscreen', 'viewport.toggleCameraPreview'],
    ]);

    // Collides with view.commandPalette alternate Mod+P.
    expect(findEditorHotkeyConflicts('file.saveAll', 'Mod+P', undefined, 'linux')).toEqual([
      'view.commandPalette',
    ]);
    // Collides with viewport.move default W.
    expect(
      findEditorHotkeyConflicts('viewport.toggleCameraPreview', 'W', undefined, 'linux'),
    ).toEqual(['viewport.move']);
    // Respects user unbind override.
    expect(
      findEditorHotkeyConflicts(
        'viewport.toggleCameraPreview',
        'W',
        { 'viewport.move': null },
        'linux',
      ),
    ).toEqual([]);
  });

  it('validates and normalizes sparse overrides strictly via Zod', () => {
    expect(
      editorHotkeyOverridesSchema.safeParse({
        'file.saveAll': 'Mod+Alt+S',
        'viewport.toggleCameraPreview': 'C',
        'view.toggleSidebar': null,
      }).success,
    ).toBe(true);

    expect(editorHotkeyOverridesSchema.safeParse({ 'unknown.command': 'Mod+K' }).success).toBe(
      false,
    );
    expect(editorHotkeyOverridesSchema.safeParse({ 'viewport.cancel': 'X' }).success).toBe(false);
    expect(editorHotkeyOverridesSchema.safeParse({ 'file.save': 'S' }).success).toBe(false);
    expect(
      editorHotkeyOverridesSchema.safeParse({
        'file.save': `Mod+${'A'.repeat(MAX_HOTKEY_CHORD_LENGTH)}`,
      }).success,
    ).toBe(false);

    // Strips invalid entries AND redundant default-matching entries to keep overrides sparse.
    expect(
      normalizeEditorHotkeyOverrides({
        'file.saveAll': 'Mod+Alt+S',
        'file.save': 'Mod+S',
        'view.togglePreview': null,
        'unknown.command': 'Mod+K',
        'viewport.cancel': 'X',
        'viewport.move': 'Space',
        'view.toggleSidebar': null,
      }),
    ).toEqual({
      'file.saveAll': 'Mod+Alt+S',
      'view.toggleSidebar': null,
    });
  });
});

describe('classifyPreviewShortcutFrame', () => {
  const origin = ['http:', '', '127.0.0.1:1234'].join('/');
  const spoofedOrigin = ['http:', '', '127.0.0.1:9999'].join('/');
  const session = { origin, sessionToken: 'session-token' };
  const base = `${session.origin}/?sessionToken=${session.sessionToken}`;

  it('classifies edit, interactive, passive-preview, and rejects spoofed or legacy-aliased frames', () => {
    expect(classifyPreviewShortcutFrame(base, session)).toBe('interactive');
    expect(classifyPreviewShortcutFrame(`${base}&previewShortcuts=edit`, session)).toBe('edit');
    expect(classifyPreviewShortcutFrame(`${base}&previewShortcuts=passive-preview`, session)).toBe(
      'passive-preview',
    );
    // Retired legacy query param is not accepted as a dual alias.
    expect(classifyPreviewShortcutFrame(`${base}&stageViewport=edit`, session)).toBe('interactive');
    expect(classifyPreviewShortcutFrame(`${base}tampered&previewShortcuts=edit`, session)).toBe(
      'unrelated',
    );
    expect(
      classifyPreviewShortcutFrame(
        `${spoofedOrigin}/?sessionToken=session-token&previewShortcuts=edit`,
        session,
      ),
    ).toBe('unrelated');
    expect(classifyPreviewShortcutFrame(base, null)).toBe('unrelated');
    expect(classifyPreviewShortcutFrame('not-a-url', session)).toBe('unrelated');
  });
});

describe('resolveElectronMainHotkeyAction', () => {
  it('matches window commands with overrides, numpad alternates, repeat policy, and IME guard', () => {
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'F11', code: 'F11' }),
        childFrame: false,
        frameMode: 'unrelated',
        overrides: {},
        recording: false,
        platform: 'linux',
      }),
    ).toEqual({ kind: 'window', id: 'window.toggleFullscreen', execute: true });

    // Non-repeating window command suppresses execution on auto-repeat while still preventing default.
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'F11', code: 'F11', isAutoRepeat: true }),
        childFrame: false,
        frameMode: 'unrelated',
        overrides: {},
        recording: false,
        platform: 'linux',
      }),
    ).toEqual({ kind: 'window', id: 'window.toggleFullscreen', execute: false });

    // Zoom In repeats and supports numpad alternate.
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: '+', code: 'NumpadAdd', control: true, isAutoRepeat: true }),
        childFrame: false,
        frameMode: 'unrelated',
        overrides: {},
        recording: false,
        platform: 'linux',
      }),
    ).toEqual({ kind: 'window', id: 'window.zoomIn', execute: true });

    // Custom override replaces default F11 and respects macOS Mod=Meta.
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'F11', code: 'F11' }),
        childFrame: false,
        frameMode: 'unrelated',
        overrides: { 'window.toggleFullscreen': 'Mod+Alt+F' },
        recording: false,
        platform: 'mac',
      }),
    ).toBeNull();
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'f', code: 'KeyF', meta: true, alt: true }),
        childFrame: false,
        frameMode: 'unrelated',
        overrides: { 'window.toggleFullscreen': 'Mod+Alt+F' },
        recording: false,
        platform: 'mac',
      }),
    ).toEqual({ kind: 'window', id: 'window.toggleFullscreen', execute: true });

    // IME composition suppresses all shortcuts.
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'F11', code: 'F11', isComposing: true }),
        childFrame: false,
        frameMode: 'unrelated',
        overrides: {},
        recording: false,
        platform: 'linux',
      }),
    ).toBeNull();
  });

  it('pauses immediately when recording lock is active and preserves interactive frame isolation', () => {
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'F11', code: 'F11' }),
        childFrame: false,
        frameMode: 'unrelated',
        overrides: {},
        recording: true,
        platform: 'linux',
      }),
    ).toBeNull();

    // Interactive child frames own 100% of keyboard input.
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 's', code: 'KeyS', control: true }),
        childFrame: true,
        frameMode: 'interactive',
        overrides: {},
        recording: false,
        platform: 'linux',
      }),
    ).toBeNull();
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'F11', code: 'F11' }),
        childFrame: true,
        frameMode: 'interactive',
        overrides: {},
        recording: false,
        platform: 'linux',
      }),
    ).toBeNull();
  });

  it('routes edit and passive-preview child-frame shortcuts with correct boundaries', () => {
    // Edit child frame forwards modifier shortcuts (including repeat-enabled Undo/Redo).
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'z', code: 'KeyZ', control: true, isAutoRepeat: true }),
        childFrame: true,
        frameMode: 'edit',
        overrides: {},
        recording: false,
        platform: 'linux',
      }),
    ).toEqual({ kind: 'forward', id: 'edit.undo', execute: true });

    // Edit child frame lets unmodified keys pass through to viewport input owner (Fly/Pan/Tools).
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'w', code: 'KeyW' }),
        childFrame: true,
        frameMode: 'edit',
        overrides: {},
        recording: false,
        platform: 'linux',
      }),
    ).toBeNull();

    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'm', code: 'KeyM', control: true, alt: true }),
        childFrame: true,
        frameMode: 'edit',
        overrides: { 'viewport.move': 'Mod+Alt+M' },
        recording: false,
        platform: 'linux',
      }),
    ).toBeNull();

    // Passive preview forwards global/workbench modifier shortcuts and window shortcuts.
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'p', code: 'KeyP', control: true }),
        childFrame: true,
        frameMode: 'passive-preview',
        overrides: {},
        recording: false,
        platform: 'linux',
      }),
    ).toEqual({ kind: 'forward', id: 'view.commandPalette', execute: true });

    // Passive preview never leaks viewport-edit shortcuts (even if rebound to a modifier chord).
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'k', code: 'KeyK', control: true }),
        childFrame: true,
        frameMode: 'passive-preview',
        overrides: { 'viewport.toggleCameraPreview': 'Mod+K' },
        recording: false,
        platform: 'linux',
      }),
    ).toBeNull();

    // Passive preview does not forward unmodified function keys.
    expect(
      resolveElectronMainHotkeyAction({
        input: input({ key: 'F11', code: 'F11' }),
        childFrame: true,
        frameMode: 'passive-preview',
        overrides: {},
        recording: false,
        platform: 'linux',
      }),
    ).toBeNull();
  });
});
