import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { EditorHotkeysProvider } from '@/hotkeys/EditorHotkeysProvider';
import { dispatchEditorHotkey } from '@/hotkeys/editor-hotkey-dispatcher';
import { Dialog, DialogContent, DialogTitle } from '@/components/ui/dialog';
import { Sheet, SheetContent, SheetTitle } from '@/components/ui/sheet';
import { WORKSPACE_TOOLBAR_COMMAND_EVENT } from '@/workspace/workspace-toolbar-events';

import { usePreferencesStore } from '@/stores/preferences-store';

afterEach(() => {
  cleanup();
  usePreferencesStore.getState().resetAllHotkeys();
});

describe('renderer hotkey isolation', () => {
  it.each(['dialog', 'sheet'] as const)('suspends shortcuts inside an open %s', (kind) => {
    const listener = vi.fn();
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    const modal =
      kind === 'dialog' ? (
        <Dialog open>
          <DialogContent>
            <DialogTitle>Modal</DialogTitle>
            <input aria-label="Field" />
          </DialogContent>
        </Dialog>
      ) : (
        <Sheet open>
          <SheetContent>
            <SheetTitle>Modal</SheetTitle>
            <input aria-label="Field" />
          </SheetContent>
        </Sheet>
      );
    try {
      const view = render(<EditorHotkeysProvider>{modal}</EditorHotkeysProvider>);
      fireEvent.keyDown(screen.getByLabelText('Field'), { key: 's', ctrlKey: true });
      fireEvent.keyUp(screen.getByLabelText('Field'), { key: 's', ctrlKey: true });
      expect(dispatchEditorHotkey('file.save')).toBe(false);
      expect(listener).not.toHaveBeenCalled();
      view.rerender(
        <EditorHotkeysProvider>
          <div />
        </EditorHotkeysProvider>,
      );
      fireEvent.keyDown(document.body, { key: 's', ctrlKey: true });
      expect(listener).toHaveBeenCalledTimes(1);
      fireEvent.keyUp(document.body, { key: 's', ctrlKey: true });
    } finally {
      window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    }
  });

  it('applies live overrides and dispatches each event once', () => {
    const listener = vi.fn();
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    try {
      render(
        <EditorHotkeysProvider>
          <div />
        </EditorHotkeysProvider>,
      );
      act(() => usePreferencesStore.getState().setHotkeyOverride('file.save', 'Control+Shift+K'));
      fireEvent.keyDown(document.body, { key: 's', ctrlKey: true });
      fireEvent.keyUp(document.body, { key: 's', ctrlKey: true });
      expect(listener).not.toHaveBeenCalled();
      fireEvent.keyDown(document.body, { key: 'k', ctrlKey: true, shiftKey: true });
      fireEvent.keyUp(document.body, { key: 'k', ctrlKey: true, shiftKey: true });
      expect(listener).toHaveBeenCalledTimes(1);
      const event = new KeyboardEvent('keydown', { cancelable: true });
      expect(dispatchEditorHotkey('file.save', event)).toBe(true);
      expect(dispatchEditorHotkey('file.save', event)).toBe(false);
      expect(listener).toHaveBeenCalledTimes(2);
    } finally {
      window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    }
  });

  it('rejects consumed, composing, repeated and inactive-pane shortcuts', () => {
    const view = render(
      <div data-workbench-editor-pane="inactive" inert>
        <button>Inactive</button>
      </div>,
    );
    const consumed = new KeyboardEvent('keydown', { cancelable: true });
    consumed.preventDefault();
    expect(dispatchEditorHotkey('file.save', consumed)).toBe(false);
    expect(
      dispatchEditorHotkey('file.save', new KeyboardEvent('keydown', { isComposing: true })),
    ).toBe(false);
    expect(dispatchEditorHotkey('file.save', new KeyboardEvent('keydown', { repeat: true }))).toBe(
      false,
    );
    act(() => screen.getByRole('button').focus());
    expect(dispatchEditorHotkey('file.save')).toBe(false);
    view.unmount();
  });
});
