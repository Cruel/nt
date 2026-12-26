import { HotkeysProvider } from '@tanstack/react-hotkeys';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { CommandPaletteDialog } from '@/workspace/CommandPaletteDialog';
import { useProjectStore } from '@/project/project-store';
import { EDITOR_HOTKEYS } from '../../shared/editor-hotkeys';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { buildSettingsTab } from '@/workbench/editor-registry';
import {
  clearWorkbenchRevealTargets,
  consumeWorkbenchRevealTarget,
} from '@/workbench/workbench-navigation';
import { usePreferencesStore } from '@/stores/preferences-store';

beforeEach(() => {
  vi.stubGlobal('devicePixelRatio', 1);
  useProjectStore.getState().clearProject();
  usePreferencesStore.getState().resetToDefaults();
  clearWorkbenchRevealTargets();
  vi.mocked(window.noveltea.resolveProjectOriginalAssetUrl).mockClear();
  vi.mocked(window.noveltea.requestImageThumbnail).mockClear();
});

describe('CommandPaletteDialog', () => {
  it('renders image asset thumbnails in command results', async () => {
    const project = createAuthoringProject();
    project.assets.logo = {
      id: 'logo',
      label: 'Logo',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/logo.png' },
        aliases: [],
        extension: '.png',
        imageMetadata: { width: 256, height: 256, hasAlpha: true, orientation: 1 },
      },
    };
    useProjectStore.getState().loadProjectDocument({
      document: project,
      projectPath: '/mock',
      projectFilePath: '/mock/project.yaml',
      projectSessionId: '11111111-1111-4111-8111-111111111111',
    });

    render(
      <CommandPaletteDialog open project={project} onOpenChange={vi.fn()} onOpenTab={vi.fn()} />,
    );

    expect(screen.getByText('Logo')).toBeInTheDocument();
    await waitFor(() => expect(screen.getByAltText('Logo')).toBeInTheDocument());
    expect(window.noveltea.requestImageThumbnail).toHaveBeenCalledWith({
      source: {
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        assetId: 'logo',
        projectRelativePath: 'assets/images/logo.png',
        width: 256,
        height: 256,
        orientation: 1,
      },
      variant: { kind: 'profile', profile: 'list' },
    });
    expect(window.noveltea.resolveProjectOriginalAssetUrl).not.toHaveBeenCalled();
    expect(screen.getByAltText('Logo')).toHaveAttribute(
      'src',
      expect.stringContaining('noveltea-thumbnail:'),
    );
  });

  it('opens the shared reset-settings confirmation from the command palette', () => {
    usePreferencesStore.getState().setTheme('dark');
    const onOpenTab = vi.fn();
    render(
      <CommandPaletteDialog open project={null} onOpenChange={vi.fn()} onOpenTab={onOpenTab} />,
    );

    fireEvent.click(screen.getByRole('button', { name: 'Reset All Settings' }));

    expect(onOpenTab).toHaveBeenCalledWith(buildSettingsTab());
    expect(consumeWorkbenchRevealTarget(buildSettingsTab())).toMatchObject({
      id: 'settings.reset',
    });
  });

  it('renders live platform-formatted shortcut chips for palette actions and updates on rebind or unbind', () => {
    render(
      <HotkeysProvider
        appHotkeys={EDITOR_HOTKEYS}
        defaultOptions={{ platform: 'mac', formatForDisplay: { separatorToken: '' } }}
      >
        <CommandPaletteDialog open project={null} onOpenChange={vi.fn()} onOpenTab={vi.fn()} />
      </HotkeysProvider>,
    );

    const newProjectRow = screen.getByRole('button', { name: /New Project/u });
    expect(newProjectRow.querySelector('[data-slot="selector-item-shortcut"]')).toHaveTextContent(
      '⌘N',
    );
    const openProjectRow = screen.getByRole('button', { name: /Open Project/u });
    expect(openProjectRow.querySelector('[data-slot="selector-item-shortcut"]')).toHaveTextContent(
      '⌘O',
    );

    act(() => {
      usePreferencesStore.getState().setHotkeyOverride('file.new', 'Mod+Shift+N');
      usePreferencesStore.getState().setHotkeyOverride('file.open', null);
    });

    expect(newProjectRow.querySelector('[data-slot="selector-item-shortcut"]')).toHaveTextContent(
      '⇧⌘N',
    );
    expect(openProjectRow.querySelector('[data-slot="selector-item-shortcut"]')).toBeNull();
  });
});
