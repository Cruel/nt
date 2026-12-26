import { HotkeysProvider } from '@tanstack/react-hotkeys';
import { act, fireEvent, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it } from 'vite-plus/test';
import { AppMenuBar } from '@/components/app-menu-bar';
import { toJsonValue } from '@/project/json-value';
import { useProjectStore } from '@/project/project-store';
import { usePreferencesStore } from '@/stores/preferences-store';
import { EDITOR_HOTKEYS } from '../../shared/editor-hotkeys';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';

beforeEach(() => {
  useProjectStore.getState().clearProject();
  usePreferencesStore.getState().resetToDefaults();
});

describe('AppMenuBar', () => {
  it('keeps Save and Save All inactive for autosaving settings but enables them for a dirty Room', async () => {
    const user = userEvent.setup();
    const saved = createAuthoringProject();
    const working = structuredClone(saved);
    act(() => {
      useProjectStore.getState().loadProjectDocument({
        document: toJsonValue(saved),
        savedDocument: toJsonValue(saved),
        projectPath: '/mock/project',
        projectFilePath: '/mock/project/project.yaml',
      });
    });
    render(<AppMenuBar />);
    expect(screen.getByTitle('Save')).toBeDisabled();

    working.project.name = 'New title';
    working.settings.display.barColor = '#aabbcc';
    act(() => {
      useProjectStore.getState().replaceDocumentFromCommand(toJsonValue(working), 0);
    });
    expect(screen.getByTitle('Save')).toBeDisabled();

    const fileMenu = screen.getByRole('menuitem', { name: 'File' });
    fireEvent.pointerDown(fileMenu, { button: 0, pointerType: 'mouse' });
    await user.click(fileMenu);
    expect(await screen.findByRole('menuitem', { name: 'SaveCtrl+S' })).toHaveAttribute(
      'aria-disabled',
      'true',
    );
    expect(screen.getByRole('menuitem', { name: 'Save All' })).toHaveAttribute(
      'aria-disabled',
      'true',
    );

    working.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    act(() => {
      useProjectStore.getState().replaceDocumentFromCommand(toJsonValue(working), 1);
    });
    expect(screen.getByTitle('Save')).toBeEnabled();
    expect(screen.getByRole('menuitem', { name: 'Save All' })).not.toHaveAttribute(
      'aria-disabled',
      'true',
    );
  });

  it('derives File, Edit, and View shortcuts from the registry and updates live on rebind, unbind, and reset', async () => {
    const user = userEvent.setup();
    render(
      <HotkeysProvider appHotkeys={EDITOR_HOTKEYS} defaultOptions={{ platform: 'linux' }}>
        <AppMenuBar />
      </HotkeysProvider>,
    );

    const viewMenu = screen.getByRole('menuitem', { name: 'View' });
    fireEvent.pointerDown(viewMenu, { button: 0, pointerType: 'mouse' });
    await user.click(viewMenu);
    expect(
      await screen.findByRole('menuitem', { name: 'Command Palette…Ctrl+Shift+P' }),
    ).toBeInTheDocument();
    expect(screen.getByRole('menuitem', { name: 'Actual SizeCtrl+0' })).toBeInTheDocument();
    expect(screen.getByRole('menuitem', { name: 'Zoom InCtrl+=' })).toBeInTheDocument();
    expect(screen.getByRole('menuitem', { name: 'Zoom OutCtrl+-' })).toBeInTheDocument();
    expect(screen.getByRole('menuitem', { name: 'Toggle Bottom PanelCtrl+J' })).toBeInTheDocument();
    expect(screen.getByRole('menuitemcheckbox', { name: 'Show Preview' })).toBeInTheDocument();

    act(() => {
      usePreferencesStore.getState().setHotkeyOverride('view.commandPalette', 'Mod+K');
      usePreferencesStore.getState().setHotkeyOverride('view.toggleBottomPanel', null);
      usePreferencesStore.getState().setHotkeyOverride('view.togglePreview', 'Mod+Shift+V');
    });

    expect(screen.getByRole('menuitem', { name: 'Command Palette…Ctrl+K' })).toBeInTheDocument();
    const bottomPanelItem = screen.getByRole('menuitem', { name: 'Toggle Bottom Panel' });
    expect(bottomPanelItem.querySelector('[data-slot="menubar-shortcut"]')).toBeNull();
    expect(
      screen.getByRole('menuitemcheckbox', { name: 'Show PreviewCtrl+Shift+V' }),
    ).toBeInTheDocument();

    act(() => {
      usePreferencesStore.getState().resetHotkeyOverride('view.commandPalette');
      usePreferencesStore.getState().resetHotkeyOverride('view.toggleBottomPanel');
      usePreferencesStore.getState().resetHotkeyOverride('view.togglePreview');
    });

    expect(
      screen.getByRole('menuitem', { name: 'Command Palette…Ctrl+Shift+P' }),
    ).toBeInTheDocument();
    expect(screen.getByRole('menuitem', { name: 'Toggle Bottom PanelCtrl+J' })).toBeInTheDocument();
    const showPreviewItem = screen.getByRole('menuitemcheckbox', { name: 'Show Preview' });
    expect(showPreviewItem.querySelector('[data-slot="menubar-shortcut"]')).toBeNull();
  });
});
