import { HotkeysProvider } from '@tanstack/react-hotkeys';
import { act, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { BuiltinViewportPreview } from '@/preview/BuiltinViewportPreview';
import { usePreferencesStore } from '@/stores/preferences-store';
import { EDITOR_HOTKEYS } from '../../shared/editor-hotkeys';

vi.mock('@/hooks/use-engine-preview', () => ({
  useEnginePreview: () => ({
    loadSession: vi.fn().mockResolvedValue(undefined),
    setStageViewportStyle: vi.fn().mockResolvedValue(undefined),
    setEngineSettings: vi.fn().mockResolvedValue(undefined),
    iframeRef: { current: null },
    iframeSrc: null,
    origin: null,
    sessionToken: null,
    retry: vi.fn(),
  }),
}));

vi.mock('@/components/engine-preview-host', () => ({
  EnginePreviewHost: () => <div data-testid="builtin-host" />,
}));

afterEach(() => {
  usePreferencesStore.getState().resetToDefaults();
});

describe('BuiltinViewportPreview shortcut labels', () => {
  it('derives tool tooltips and status hints dynamically and omits unbound badges', () => {
    render(
      <HotkeysProvider appHotkeys={EDITOR_HOTKEYS} defaultOptions={{ platform: 'linux' }}>
        <BuiltinViewportPreview space="canvas-2d" />
      </HotkeysProvider>,
    );

    expect(screen.getByRole('button', { name: 'Transform' })).toHaveAttribute(
      'title',
      'Transform (Q)',
    );
    expect(screen.getByRole('button', { name: 'Move' })).toHaveAttribute('title', 'Move (W)');
    expect(screen.getByRole('button', { name: 'Rotate' })).toHaveAttribute('title', 'Rotate (E)');
    expect(screen.getByRole('button', { name: 'Scale' })).toHaveAttribute('title', 'Scale (R)');
    expect(screen.getByRole('button', { name: 'Pivot' })).toHaveAttribute('title', 'Pivot (V)');
    expect(screen.getByRole('button', { name: 'World' })).toHaveAttribute('title', 'World (T)');

    const hints = document.querySelector('[data-slot="viewport-shortcut-hints"]');
    expect(hints).not.toBeNull();
    expect(hints?.textContent).toContain('W');
    expect(hints?.textContent).toContain('V');
    expect(hints?.textContent).toContain('P');

    act(() => {
      usePreferencesStore.getState().setHotkeyOverride('viewport.move', 'G');
      usePreferencesStore.getState().setHotkeyOverride('viewport.pivot', null);
      usePreferencesStore.getState().setHotkeyOverride('viewport.toggleCameraPreview', null);
    });

    expect(screen.getByRole('button', { name: 'Move' })).toHaveAttribute('title', 'Move (G)');
    expect(screen.getByRole('button', { name: 'Pivot' })).toHaveAttribute('title', 'Pivot');
    expect(hints?.textContent).toContain('G');
    expect(hints?.textContent).not.toContain('Pivot');
    expect(hints?.textContent).not.toContain('Camera preview');
  });
});
