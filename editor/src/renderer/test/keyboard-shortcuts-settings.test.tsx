import { HotkeysProvider } from '@tanstack/react-hotkeys';
import { fireEvent, render, screen, within } from '@testing-library/react';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { KeyboardShortcutsSettings } from '@/components/KeyboardShortcutsSettings';
import { usePreferencesStore } from '@/stores/preferences-store';
import {
  WorkbenchEditorLocationProvider,
  type WorkbenchEditorLocation,
} from '@/workbench/workbench-editor-location';
import {
  EDITOR_HOTKEYS,
  EDITOR_HOTKEY_IDS,
  resolveEffectiveEditorHotkeys,
} from '../../shared/editor-hotkeys';

function renderShortcuts(options?: {
  platform?: 'linux' | 'windows' | 'mac';
  location?: WorkbenchEditorLocation;
}) {
  const platform = options?.platform ?? 'linux';
  const content = (
    <HotkeysProvider appHotkeys={EDITOR_HOTKEYS} defaultOptions={{ platform }}>
      <KeyboardShortcutsSettings />
    </HotkeysProvider>
  );
  if (options?.location) {
    return render(
      <WorkbenchEditorLocationProvider location={options.location}>
        {content}
      </WorkbenchEditorLocationProvider>,
    );
  }
  return render(content);
}

function getCommandRow(id: string): HTMLElement {
  const row = document.querySelector(`[data-workbench-anchor="settings.shortcuts.${id}"]`);
  if (!row) throw new Error(`Missing shortcut row for ${id}`);
  return row as HTMLElement;
}

describe('KeyboardShortcutsSettings', () => {
  beforeEach(() => {
    usePreferencesStore.getState().resetToDefaults();
    vi.mocked(window.noveltea.setHotkeyRecording).mockClear();
  });

  it('lists all registered commands under localized categories with unbound, fixed, and modified indicators but no per-row scope badges', () => {
    usePreferencesStore.getState().setHotkeyOverride('file.save', 'Mod+K');
    renderShortcuts({ platform: 'linux' });

    const categoryTitles = Array.from(
      document.querySelectorAll('[data-slot="shortcut-category-title"]'),
    ).map((element) => element.textContent);
    expect(categoryTitles).toEqual(['File', 'Edit', 'View & Workbench', 'Window', 'Viewport Edit']);

    for (const id of EDITOR_HOTKEY_IDS) {
      expect(getCommandRow(id)).toBeInTheDocument();
    }

    // Customized command exposes a Modified indicator; descriptions stay out of the row
    const saveRow = within(getCommandRow('file.save'));
    expect(saveRow.getByText('Save')).toBeInTheDocument();
    expect(saveRow.getByText('Modified')).toBeInTheDocument();
    expect(saveRow.getByText('Ctrl+K')).toBeInTheDocument();
    expect(saveRow.queryByText('Save the active editor or document.')).not.toBeInTheDocument();

    // Unbound-by-default command displays explicit Unbound state
    const saveAllRow = within(getCommandRow('file.saveAll'));
    expect(saveAllRow.getByText('Save All')).toBeInTheDocument();
    expect(saveAllRow.getByText('Unbound')).toBeInTheDocument();

    // Scope already follows from the category heading, so rows do not repeat it
    expect(within(getCommandRow('edit.undo')).queryByText('Workbench')).not.toBeInTheDocument();
    expect(
      within(getCommandRow('viewport.toggleCameraPreview')).queryByText('Viewport Edit'),
    ).not.toBeInTheDocument();

    // Non-rebindable viewport.cancel is fixed and disabled, without unbind/reset actions
    const cancelRow = within(getCommandRow('viewport.cancel'));
    expect(cancelRow.getByText('Fixed')).toBeInTheDocument();
    expect(
      cancelRow.getByRole('button', { name: 'Record shortcut for Cancel / Clear Selection' }),
    ).toBeDisabled();
    expect(cancelRow.queryByRole('button', { name: /^Unbind / })).not.toBeInTheDocument();
  });

  it('offers per-row unbind and reset actions only when they apply', () => {
    usePreferencesStore.getState().setHotkeyOverride('file.save', 'Mod+K');
    renderShortcuts({ platform: 'linux' });

    const saveRow = within(getCommandRow('file.save'));
    expect(saveRow.getByRole('button', { name: 'Unbind Save' })).toBeInTheDocument();
    expect(saveRow.getByRole('button', { name: 'Reset Save' })).toBeInTheDocument();

    const saveAllRow = within(getCommandRow('file.saveAll'));
    expect(saveAllRow.queryByRole('button', { name: 'Unbind Save All' })).not.toBeInTheDocument();
    expect(saveAllRow.queryByRole('button', { name: 'Reset Save All' })).not.toBeInTheDocument();
  });

  it('filters commands by localized label, description, category, semantic ID, and formatted binding', () => {
    renderShortcuts({ platform: 'linux' });
    const search = screen.getByRole('textbox', { name: 'Search keyboard shortcuts' });

    // By semantic command ID
    fireEvent.change(search, { target: { value: 'viewport.toggleCameraPreview' } });
    expect(
      document.querySelector(
        '[data-workbench-anchor="settings.shortcuts.viewport.toggleCameraPreview"]',
      ),
    ).toBeInTheDocument();
    expect(
      document.querySelector('[data-workbench-anchor="settings.shortcuts.file.save"]'),
    ).toBeNull();

    // By formatted binding
    fireEvent.change(search, { target: { value: 'F11' } });
    expect(
      document.querySelector(
        '[data-workbench-anchor="settings.shortcuts.window.toggleFullscreen"]',
      ),
    ).toBeInTheDocument();
    expect(
      document.querySelector('[data-workbench-anchor="settings.shortcuts.file.save"]'),
    ).toBeNull();

    // By localized description
    fireEvent.change(search, { target: { value: 'Chromium Developer Tools' } });
    expect(
      document.querySelector('[data-workbench-anchor="settings.shortcuts.window.toggleDevTools"]'),
    ).toBeInTheDocument();

    // By localized category
    fireEvent.change(search, { target: { value: 'Viewport Edit' } });
    expect(
      document.querySelector('[data-workbench-anchor="settings.shortcuts.viewport.move"]'),
    ).toBeInTheDocument();

    // Empty state
    fireEvent.change(search, { target: { value: 'nonexistent-command-xyz' } });
    expect(screen.getByText('No shortcuts match your search.')).toBeInTheDocument();
  });

  it('records a valid chord, shows held modifiers during capture, toggles the main recording lock, and clears on Backspace/Delete', () => {
    renderShortcuts({ platform: 'linux' });

    const saveAllRow = within(getCommandRow('file.saveAll'));
    const recordBtn = saveAllRow.getByRole('button', { name: 'Record shortcut for Save All' });
    fireEvent.click(recordBtn);

    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(true);
    expect(recordBtn).toHaveTextContent('Press shortcut…');

    // Hold Control + Shift modifiers and verify live held-modifier readout
    fireEvent.keyDown(window, { key: 'Control', code: 'ControlLeft', ctrlKey: true });
    fireEvent.keyDown(window, { key: 'Shift', code: 'ShiftLeft', ctrlKey: true, shiftKey: true });
    expect(recordBtn).toHaveTextContent('Ctrl + Shift + …');

    // Commit valid chord
    fireEvent.keyDown(window, {
      key: 'k',
      code: 'KeyK',
      ctrlKey: true,
      shiftKey: true,
    });
    fireEvent.keyUp(window, { key: 'Shift', code: 'ShiftLeft', ctrlKey: true });
    fireEvent.keyUp(window, { key: 'Control', code: 'ControlLeft' });

    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(false);
    expect(usePreferencesStore.getState().hotkeys['file.saveAll']).toBe('Mod+Shift+K');
    expect(saveAllRow.getByText('Ctrl+Shift+K')).toBeInTheDocument();

    // Clear/unbind via Backspace during recording
    fireEvent.click(recordBtn);
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(true);
    fireEvent.keyDown(window, { key: 'Backspace', code: 'Backspace' });
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(false);
    expect(usePreferencesStore.getState().hotkeys['file.saveAll']).toBeUndefined();
    expect(saveAllRow.getByText('Unbound')).toBeInTheDocument();

    // Also unbind a default-bound command via Delete during recording
    const saveRow = within(getCommandRow('file.save'));
    fireEvent.click(saveRow.getByRole('button', { name: 'Record shortcut for Save' }));
    fireEvent.keyDown(window, { key: 'Delete', code: 'Delete' });
    expect(usePreferencesStore.getState().hotkeys['file.save']).toBeNull();
    expect(saveRow.getByText('Unbound')).toBeInTheDocument();
  });

  it('cancels recording and releases the main lock on Escape, Tab, click-outside, window blur, tab hide, and unmount', () => {
    const location: WorkbenchEditorLocation = {
      tabId: 'tab:settings',
      groupId: 'group:1',
      isActiveInGroup: true,
      isVisible: true,
    };
    const { rerender, unmount } = renderShortcuts({ platform: 'linux', location });
    const recordBtn = () =>
      within(getCommandRow('file.save')).getByRole('button', { name: 'Record shortcut for Save' });

    // 1. Escape
    fireEvent.click(recordBtn());
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(true);
    fireEvent.keyDown(window, { key: 'Escape', code: 'Escape' });
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(false);
    expect(recordBtn()).toHaveAttribute('aria-pressed', 'false');

    // 2. Tab
    fireEvent.click(recordBtn());
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(true);
    fireEvent.keyDown(window, { key: 'Tab', code: 'Tab' });
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(false);
    expect(recordBtn()).toHaveAttribute('aria-pressed', 'false');

    // 3. Click outside
    fireEvent.click(recordBtn());
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(true);
    fireEvent.pointerDown(document.body);
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(false);
    expect(recordBtn()).toHaveAttribute('aria-pressed', 'false');

    // 4. Window blur
    fireEvent.click(recordBtn());
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(true);
    fireEvent.blur(window);
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(false);
    expect(recordBtn()).toHaveAttribute('aria-pressed', 'false');

    // 5. Settings tab hide
    fireEvent.click(recordBtn());
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(true);
    rerender(
      <WorkbenchEditorLocationProvider location={{ ...location, isVisible: false }}>
        <HotkeysProvider appHotkeys={EDITOR_HOTKEYS} defaultOptions={{ platform: 'linux' }}>
          <KeyboardShortcutsSettings />
        </HotkeysProvider>
      </WorkbenchEditorLocationProvider>,
    );
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(false);
    expect(recordBtn()).toHaveAttribute('aria-pressed', 'false');

    // Restore visible, start recording, and 6. Unmount
    rerender(
      <WorkbenchEditorLocationProvider location={{ ...location, isVisible: true }}>
        <HotkeysProvider appHotkeys={EDITOR_HOTKEYS} defaultOptions={{ platform: 'linux' }}>
          <KeyboardShortcutsSettings />
        </HotkeysProvider>
      </WorkbenchEditorLocationProvider>,
    );
    fireEvent.click(recordBtn());
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(true);
    unmount();
    expect(window.noveltea.setHotkeyRecording).toHaveBeenLastCalledWith(false);
  });

  it('enforces scope-aware validation and displays non-blocking RMB+Fly overlap notes in viewport-edit', () => {
    renderShortcuts({ platform: 'linux' });

    // Unmodified letter rejected in global scope
    const saveRow = within(getCommandRow('file.save'));
    fireEvent.click(saveRow.getByRole('button', { name: 'Record shortcut for Save' }));
    fireEvent.keyDown(window, { key: 'a', code: 'KeyA' });
    expect(saveRow.getByRole('alert')).toHaveTextContent(
      'Shortcuts in this scope require a primary modifier or a function key (F1–F24).',
    );
    expect(usePreferencesStore.getState().hotkeys['file.save']).toBeUndefined();
    // Recording stays active; cancel cleanly
    fireEvent.keyDown(window, { key: 'Escape', code: 'Escape' });

    // Reserved Space rejected in viewport-edit scope
    const frameRow = within(getCommandRow('viewport.frame'));
    fireEvent.click(frameRow.getByRole('button', { name: 'Record shortcut for Frame Selection' }));
    fireEvent.keyDown(window, { key: ' ', code: 'Space' });
    expect(frameRow.getByRole('alert')).toHaveTextContent(
      'Space and Escape are reserved in Viewport Edit mode.',
    );
    expect(usePreferencesStore.getState().hotkeys['viewport.frame']).toBeUndefined();

    // Unmodified 'A' is valid in viewport-edit and displays the non-blocking RMB+Fly overlap note
    fireEvent.keyDown(window, { key: 'a', code: 'KeyA' });
    expect(usePreferencesStore.getState().hotkeys['viewport.frame']).toBe('A');
    expect(
      frameRow.getByText(
        'While holding right-mouse in a 3D viewport, W/A/S/D/Q/E control Fly movement before viewport shortcuts.',
      ),
    ).toBeInTheDocument();
  });

  it('detects overlapping-scope conflicts and supports Cancel vs atomic Assign & Unbind Conflicting', () => {
    renderShortcuts({ platform: 'linux' });

    const saveAllRow = within(getCommandRow('file.saveAll'));
    fireEvent.click(saveAllRow.getByRole('button', { name: 'Record shortcut for Save All' }));
    fireEvent.keyDown(window, { key: 's', code: 'KeyS', ctrlKey: true });

    // Inline conflict prompt names Save and leaves preferences untouched until confirmed
    const conflictAlert = saveAllRow.getByRole('alert');
    expect(conflictAlert).toHaveTextContent('Ctrl+S is already assigned to Save.');
    expect(usePreferencesStore.getState().hotkeys['file.saveAll']).toBeUndefined();
    expect(usePreferencesStore.getState().hotkeys['file.save']).toBeUndefined();

    // Cancel preserves both bindings
    fireEvent.click(within(conflictAlert).getByRole('button', { name: 'Cancel' }));
    expect(saveAllRow.queryByRole('alert')).not.toBeInTheDocument();
    expect(usePreferencesStore.getState().hotkeys).toEqual({});

    // Re-trigger conflict and click Assign & Unbind Conflicting
    fireEvent.click(saveAllRow.getByRole('button', { name: 'Record shortcut for Save All' }));
    fireEvent.keyDown(window, { key: 's', code: 'KeyS', ctrlKey: true });
    fireEvent.click(saveAllRow.getByRole('button', { name: 'Assign & Unbind Conflicting' }));

    expect(usePreferencesStore.getState().hotkeys).toEqual({
      'file.save': null,
      'file.saveAll': 'Mod+S',
    });
    expect(within(getCommandRow('file.save')).getByText('Unbound')).toBeInTheDocument();
    expect(saveAllRow.getByText('Ctrl+S')).toBeInTheDocument();
  });

  it('supports per-command Unbind, per-command Reset restoring alternates, and confirmed Reset all shortcuts', () => {
    usePreferencesStore.getState().setHotkeyOverride('edit.redo', 'Mod+Alt+R');
    usePreferencesStore.getState().setHotkeyOverride('viewport.frame', 'G');
    renderShortcuts({ platform: 'linux' });

    // Per-command Unbind
    const frameRow = within(getCommandRow('viewport.frame'));
    fireEvent.click(frameRow.getByRole('button', { name: 'Unbind Frame Selection' }));
    expect(usePreferencesStore.getState().hotkeys['viewport.frame']).toBeNull();
    expect(frameRow.getByText('Unbound')).toBeInTheDocument();

    // Per-command Reset restores default + built-in alternates for edit.redo
    const redoRow = within(getCommandRow('edit.redo'));
    fireEvent.click(redoRow.getByRole('button', { name: 'Reset Redo' }));
    expect(usePreferencesStore.getState().hotkeys['edit.redo']).toBeUndefined();
    expect(
      resolveEffectiveEditorHotkeys('edit.redo', usePreferencesStore.getState().hotkeys, 'linux'),
    ).toEqual(['Mod+Shift+Z', 'Mod+Y']);
    expect(
      resolveEffectiveEditorHotkeys('edit.redo', usePreferencesStore.getState().hotkeys, 'mac'),
    ).toEqual(['Mod+Shift+Z', 'Mod+Y', 'Control+Y']);

    // Confirmed Reset all shortcuts
    const resetAllBtn = screen.getByRole('button', { name: 'Reset all shortcuts' });
    expect(resetAllBtn).toBeEnabled();
    fireEvent.click(resetAllBtn);

    const dialog = screen.getByRole('dialog');
    expect(within(dialog).getByText('Reset all keyboard shortcuts?')).toBeInTheDocument();
    fireEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(usePreferencesStore.getState().hotkeys['viewport.frame']).toBeNull();

    fireEvent.click(resetAllBtn);
    fireEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Reset All Shortcuts' }),
    );
    expect(usePreferencesStore.getState().hotkeys).toEqual({});
    expect(resetAllBtn).toBeDisabled();
  });

  it('formats bindings using macOS symbols when provider platform is mac', () => {
    renderShortcuts({ platform: 'mac' });
    const saveRow = within(getCommandRow('file.save'));
    expect(saveRow.getByText('⌘ S')).toBeInTheDocument();
  });
});
