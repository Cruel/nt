import { describe, expect, it } from 'vite-plus/test';
import {
  resolveEditorShortcutCommand,
  classifyPreviewShortcutFrame,
  type EditorShortcutInput,
} from '../../shared/editor-shortcuts';

function input(overrides: Partial<EditorShortcutInput>): EditorShortcutInput {
  return {
    type: 'keyDown',
    key: '',
    control: true,
    meta: false,
    alt: false,
    shift: false,
    isComposing: false,
    ...overrides,
  };
}

describe('editor shortcuts', () => {
  it('resolves history shortcuts only for an authenticated Edit frame', () => {
    const session = { origin: 'http://127.0.0.1:1234', sessionToken: 'session' };
    const base = session.origin + '/?sessionToken=session';
    expect(classifyPreviewShortcutFrame(base, session)).toBe('interactive');
    expect(classifyPreviewShortcutFrame(base + '&stageViewport=edit', session)).toBe('stage-edit');
    expect(classifyPreviewShortcutFrame(base + 'bad&stageViewport=edit', session)).toBe(
      'unrelated',
    );
    expect(
      classifyPreviewShortcutFrame(
        'https://example.com/?sessionToken=session&stageViewport=edit',
        session,
      ),
    ).toBe('unrelated');
    expect(resolveEditorShortcutCommand(input({ key: 'z' }), true)).toBe('undo');
    expect(resolveEditorShortcutCommand(input({ key: 'z', shift: true }), true)).toBe('redo');
    expect(resolveEditorShortcutCommand(input({ key: 'y' }), true)).toBe('redo');
    expect(resolveEditorShortcutCommand(input({ key: 'z' }))).toBeNull();
    expect(resolveEditorShortcutCommand(input({ key: 'y' }))).toBeNull();
    for (const [key, tool] of [
      ['q', 'stage-select'],
      ['w', 'stage-move'],
      ['e', 'stage-rotate'],
      ['r', 'stage-scale'],
      ['t', 'stage-orientation'],
      ['v', 'stage-pivot'],
      ['f', 'stage-frame'],
      ['Escape', 'stage-cancel'],
    ] as const) {
      expect(resolveEditorShortcutCommand(input({ key, control: false }), true)).toBe(tool);
      expect(resolveEditorShortcutCommand(input({ key, control: false }))).toBeNull();
      expect(
        resolveEditorShortcutCommand(input({ key, control: false, shift: true }), true),
      ).toBeNull();
    }
    expect(resolveEditorShortcutCommand(input({ key: 'g', control: false }), true)).toBeNull();
  });
  it.each([
    ['n', false, 'new'],
    ['o', false, 'open-project'],
    ['s', false, 'save'],
    ['s', true, 'save-as'],
    ['w', false, 'close-active-tab'],
    ['t', true, 'reopen-closed-tab'],
    ['p', false, 'command-palette'],
    ['p', true, 'command-palette'],
    ['j', false, 'toggle-bottom-panel'],
    ['`', false, 'toggle-terminal'],
    ['b', false, 'toggle-sidebar'],
  ] as const)('maps Ctrl+%s (shift=%s) to %s', (key, shift, command) => {
    expect(resolveEditorShortcutCommand(input({ key, shift }))).toBe(command);
  });

  it('supports Command shortcuts on macOS', () => {
    expect(
      resolveEditorShortcutCommand(
        input({
          key: 's',
          control: false,
          meta: true,
        }),
      ),
    ).toBe('save');
  });

  it.each([
    input({ key: 's', type: 'keyUp' }),
    input({ key: 's', control: false }),
    input({ key: 's', alt: true }),
    input({ key: 's', isComposing: true }),
    input({ key: 'o', shift: true }),
    input({ key: 't', shift: false }),
    input({ key: 'z' }),
  ])('does not claim non-global or invalid input: %o', (event) => {
    expect(resolveEditorShortcutCommand(event)).toBeNull();
  });
});
