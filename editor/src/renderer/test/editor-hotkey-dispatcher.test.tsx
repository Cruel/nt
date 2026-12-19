import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { getHotkeyManager } from '@tanstack/hotkeys';
import { useCustomHotkeys } from '@tanstack/react-hotkeys';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { EditorHotkeysProvider } from '@/hotkeys/EditorHotkeysProvider';
import { dispatchEditorHotkey } from '@/hotkeys/editor-hotkey-dispatcher';
import { Dialog, DialogContent, DialogTitle } from '@/components/ui/dialog';
import { Sheet, SheetContent, SheetTitle } from '@/components/ui/sheet';
import { Popover, PopoverContent, PopoverTrigger } from '@/components/ui/popover';
import { useHotspotFocusStore } from '@/components/hotspots/hotspot-focus-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { WORKSPACE_TOOLBAR_COMMAND_EVENT } from '@/workspace/workspace-toolbar-events';

import { usePreferencesStore } from '@/stores/preferences-store';

afterEach(() => {
  cleanup();
  usePreferencesStore.getState().resetAllHotkeys();
  useHotspotFocusStore.setState({ sessionsByTabId: {} });
});

describe('renderer hotkey isolation', () => {
  it.each(['dialog', 'sheet'] as const)(
    'suspends background shortcuts inside an open %s while preserving Base UI Escape dismissal',
    (kind) => {
      const listener = vi.fn();
      const onOpenChange = vi.fn();
      window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
      const modal =
        kind === 'dialog' ? (
          <Dialog open onOpenChange={onOpenChange}>
            <DialogContent>
              <DialogTitle>Modal</DialogTitle>
              <input aria-label="Field" />
            </DialogContent>
          </Dialog>
        ) : (
          <Sheet open onOpenChange={onOpenChange}>
            <SheetContent>
              <SheetTitle>Modal</SheetTitle>
              <input aria-label="Field" />
            </SheetContent>
          </Sheet>
        );
      try {
        const view = render(<EditorHotkeysProvider>{modal}</EditorHotkeysProvider>);
        const field = screen.getByLabelText('Field');
        fireEvent.keyDown(field, { key: 's', ctrlKey: true });
        fireEvent.keyUp(field, { key: 's', ctrlKey: true });
        expect(dispatchEditorHotkey('file.save')).toBe(false);
        expect(listener).not.toHaveBeenCalled();

        // Base UI Escape dismissal must still work while ModalHotkeyScope is active.
        fireEvent.keyDown(field, { key: 'Escape' });
        expect(onOpenChange).toHaveBeenCalledWith(false, expect.anything());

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
    },
  );

  it('does not suspend shortcuts while a non-modal Base UI Popover is open', () => {
    const listener = vi.fn();
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    try {
      render(
        <EditorHotkeysProvider>
          <Popover open>
            <PopoverTrigger>Open</PopoverTrigger>
            <PopoverContent>
              <button type="button">Popover action</button>
            </PopoverContent>
          </Popover>
        </EditorHotkeysProvider>,
      );
      const action = screen.getByRole('button', { name: 'Popover action' });
      // Base UI Popover renders with role="dialog" and data-open, but is non-modal.
      expect(action.closest('[role="dialog"][data-open]')).not.toBeNull();
      fireEvent.keyDown(action, { key: 's', ctrlKey: true });
      fireEvent.keyUp(action, { key: 's', ctrlKey: true });
      expect(listener).toHaveBeenCalledTimes(1);
      expect(dispatchEditorHotkey('file.save')).toBe(true);
      expect(listener).toHaveBeenCalledTimes(2);
    } finally {
      window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    }
  });

  it('preserves declared global/workbench scopes and syncs useCustomHotkeys updates to preferences', () => {
    function CustomSetter() {
      const { setCustomHotkey } = useCustomHotkeys();
      return (
        <button type="button" onClick={() => setCustomHotkey('file.save', 'Control+Alt+S')}>
          Rebind Save
        </button>
      );
    }
    render(
      <EditorHotkeysProvider>
        <CustomSetter />
      </EditorHotkeysProvider>,
    );
    const manager = getHotkeyManager();
    expect(manager.isScopeActive('global')).toBe(true);
    expect(manager.isScopeActive('workbench')).toBe(true);

    fireEvent.click(screen.getByRole('button', { name: 'Rebind Save' }));
    expect(usePreferencesStore.getState().hotkeys['file.save']).toBe('Control+Alt+S');
  });

  it('honors ignoreDefaultPrevented when a descendant widget consumes a key via preventDefault', () => {
    const listener = vi.fn();
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    try {
      render(
        <EditorHotkeysProvider>
          <button
            type="button"
            onKeyDown={(event) => {
              if (event.ctrlKey && event.key.toLowerCase() === 's') {
                event.preventDefault();
              }
            }}
          >
            Custom widget
          </button>
        </EditorHotkeysProvider>,
      );
      const widget = screen.getByRole('button', { name: 'Custom widget' });
      fireEvent.keyDown(widget, { key: 's', ctrlKey: true });
      fireEvent.keyUp(widget, { key: 's', ctrlKey: true });
      expect(listener).not.toHaveBeenCalled();
    } finally {
      window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    }
  });

  it('allows repeat on edit.undo/edit.redo and requires key release on non-repeating commands', () => {
    const commands: unknown[] = [];
    const listener = (event: Event) => {
      commands.push((event as CustomEvent).detail);
    };
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    try {
      render(
        <EditorHotkeysProvider>
          <div />
        </EditorHotkeysProvider>,
      );
      // edit.undo repeats while held.
      fireEvent.keyDown(document.body, { key: 'z', ctrlKey: true, repeat: false });
      fireEvent.keyDown(document.body, { key: 'z', ctrlKey: true, repeat: true });
      fireEvent.keyUp(document.body, { key: 'z', ctrlKey: true });
      expect(commands).toEqual(['undo', 'undo']);

      // file.save requires reset (fires once until released).
      commands.length = 0;
      fireEvent.keyDown(document.body, { key: 's', ctrlKey: true, repeat: false });
      fireEvent.keyDown(document.body, { key: 's', ctrlKey: true, repeat: true });
      fireEvent.keyUp(document.body, { key: 's', ctrlKey: true });
      expect(commands).toEqual(['save']);
    } finally {
      window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    }
  });

  it('routes rebound edit.undo/edit.redo keyboard events to an active Hotspot Focus session first', () => {
    const toolbarListener = vi.fn();
    const undoSpy = vi.fn();
    const redoSpy = vi.fn();
    const previousWorkbench = useWorkbenchStore.getState();
    const previousFocus = useHotspotFocusStore.getState();
    const groupId = previousWorkbench.activeGroupId;
    const tabId = 'tab:hotspot-focus-test';
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, toolbarListener);
    try {
      useWorkbenchStore.setState({
        groupsById: {
          ...previousWorkbench.groupsById,
          [groupId]: { ...previousWorkbench.groupsById[groupId]!, activeTabId: tabId },
        },
      });
      useHotspotFocusStore.setState({
        sessionsByTabId: { [tabId]: {} as never },
        undo: undoSpy,
        redo: redoSpy,
      });
      usePreferencesStore.getState().setHotkeyOverrides({
        'edit.undo': 'Control+Alt+U',
        'edit.redo': 'Control+Alt+R',
      });
      render(
        <EditorHotkeysProvider>
          <div />
        </EditorHotkeysProvider>,
      );

      fireEvent.keyDown(document.body, { key: 'u', ctrlKey: true, altKey: true });
      fireEvent.keyUp(document.body, { key: 'u', ctrlKey: true, altKey: true });
      fireEvent.keyDown(document.body, { key: 'r', ctrlKey: true, altKey: true });
      fireEvent.keyUp(document.body, { key: 'r', ctrlKey: true, altKey: true });

      expect(undoSpy).toHaveBeenCalledWith(tabId);
      expect(redoSpy).toHaveBeenCalledWith(tabId);
      expect(toolbarListener).not.toHaveBeenCalled();

      // Without an active Hotspot Focus session, rebound Undo falls back to Project history.
      useHotspotFocusStore.setState({ sessionsByTabId: {} });
      fireEvent.keyDown(document.body, { key: 'u', ctrlKey: true, altKey: true });
      fireEvent.keyUp(document.body, { key: 'u', ctrlKey: true, altKey: true });
      expect(toolbarListener).toHaveBeenCalledTimes(1);
    } finally {
      window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, toolbarListener);
      useWorkbenchStore.setState({ groupsById: previousWorkbench.groupsById });
      useHotspotFocusStore.setState({
        sessionsByTabId: {},
        undo: previousFocus.undo,
        redo: previousFocus.redo,
      });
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

  it('rejects consumed, composing, repeated, hidden, inert, and non-active-group pane shortcuts', () => {
    const activeGroupId = useWorkbenchStore.getState().activeGroupId;
    const listener = vi.fn();
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    const view = render(
      <EditorHotkeysProvider>
        <div
          data-workbench-editor-pane="inactive-inert"
          data-workbench-group-id={activeGroupId}
          inert
        >
          <button type="button">Inert</button>
        </div>
        <div
          data-workbench-editor-pane="inactive-hidden"
          data-workbench-group-id={activeGroupId}
          data-hidden="true"
        >
          <button type="button">Hidden</button>
        </div>
        <div data-workbench-editor-pane="background-group" data-workbench-group-id="group:other">
          <button type="button">Background group</button>
        </div>
        <div data-workbench-editor-pane="active-pane" data-workbench-group-id={activeGroupId}>
          <button type="button">Active group</button>
        </div>
      </EditorHotkeysProvider>,
    );
    try {
      const consumed = new KeyboardEvent('keydown', { cancelable: true });
      consumed.preventDefault();
      expect(dispatchEditorHotkey('file.save', consumed)).toBe(false);
      expect(
        dispatchEditorHotkey('file.save', new KeyboardEvent('keydown', { isComposing: true })),
      ).toBe(false);
      expect(
        dispatchEditorHotkey('file.save', new KeyboardEvent('keydown', { repeat: true })),
      ).toBe(false);

      for (const label of ['Inert', 'Hidden', 'Background group']) {
        const button = screen.getByRole('button', { name: label });
        fireEvent.keyDown(button, { key: 's', ctrlKey: true });
        fireEvent.keyUp(button, { key: 's', ctrlKey: true });
      }
      expect(listener).not.toHaveBeenCalled();

      const activeButton = screen.getByRole('button', { name: 'Active group' });
      fireEvent.keyDown(activeButton, { key: 's', ctrlKey: true });
      fireEvent.keyUp(activeButton, { key: 's', ctrlKey: true });
      expect(listener).toHaveBeenCalledTimes(1);
    } finally {
      window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
      view.unmount();
    }
  });
});
